# Verb Room

**Where the project is going and how to help:** [road to 1.0](docs/Roadmap_1.0_en.md) · [українською](docs/Roadmap_1.0_uk.md) · support the project: [ko-fi.com/bohdan_sbp](https://ko-fi.com/bohdan_sbp)

**Download:** Windows x64, macOS Universal and Linux x86_64 packages are on Ko-fi, pay what you want, including zero: [ko-fi.com/s/405ebacfcc](https://ko-fi.com/s/405ebacfcc). Project page with audio demos: [bodzijun.github.io/sbp-verb-room](https://bodzijun.github.io/sbp-verb-room/).

<details>
<summary><b>Support the project</b> (voluntary; the download is free)</summary>

Verb Room is built by one person. If it is useful to you:

- **Ko-fi** (card, or PayPal through Ko-fi, any amount): [ko-fi.com/s/405ebacfcc](https://ko-fi.com/s/405ebacfcc)
- **Monobank jar** (the page is in Ukrainian and the amount is in hryvnias, UAH: the rate is currently about 45 UAH per 1 USD; Visa and Mastercard from any country, Google Pay, Apple Pay): [send.monobank.ua/jar/7uwNLVbptd](https://send.monobank.ua/jar/7uwNLVbptd)
- **PayPal**: send to `bodzik@gmail.com`
- Questions or help: `bodzik@gmail.com`

</details>

**Latest release: [0.8.0](docs/Release_0.8.0_en.md)** · [українською](docs/Release_0.8.0_uk.md). A **CPU Mode** (**Full** / **Eco 1** / **Eco 2**) for slower computers, cheaper early reflections and lighter room changes and Motion hand-overs with the same output in **Full**, and doors made of touching segments now work in **Motion**. Previous release: [0.7.5](docs/Release_0.7.5_en.md) · [українською](docs/Release_0.7.5_uk.md) — **Link to path** can now follow the **Listener** (first-person footsteps, Forward from the direction of travel or the Listener's view), the late tail is traced faster (up to 1.7× on our machine; tail bit-for-bit hashes changed, the sound did not), a new Manual section covers performance on slower CPUs, and WebView contract is 1.7. Earlier: [0.7.0](docs/Release_0.7.0_en.md) · [українською](docs/Release_0.7.0_uk.md) — **Scene States (Preview)** for real-time room material transitions (up to 3 keys, smooth tail blending with 100 ms collapse + live direct/early/diffraction blending, **Open aperture** and opaque wall curtain presets, built-in **Studio door (Scene States, Preview)** demo room, **Scene State 1–4** host parameters, Creative **Scene state Δ** modulation target, WebView contract 1.6; note VST3 **Bypass** index `299 → 303`). See also [0.6.2](docs/Release_0.6.2_en.md) · [українською](docs/Release_0.6.2_uk.md), [0.6.1](docs/Release_0.6.1_en.md) · [українською](docs/Release_0.6.1_uk.md), [0.6.0](docs/Release_0.6.0_en.md) · [українською](docs/Release_0.6.0_uk.md), [0.5.3](docs/Release_0.5.3_en.md) · [українською](docs/Release_0.5.3_uk.md), [0.5.2](docs/Release_0.5.2_en.md) · [українською](docs/Release_0.5.2_uk.md), [0.5.1](docs/Release_0.5.1_en.md) · [українською](docs/Release_0.5.1_uk.md), [0.5.0](docs/Release_0.5.0_en.md) · [українською](docs/Release_0.5.0_uk.md) (`Out 1–4`, 32 aux inputs, Dry **Fold down**, **Sources** mixer, update checks), [0.4.0](docs/Release_0.4.0_en.md) · [українською](docs/Release_0.4.0_uk.md), [0.3.1](docs/Release_0.3.1_en.md) · [українською](docs/Release_0.3.1_uk.md) and [0.3.0](docs/Release_0.3.0_en.md) · [українською](docs/Release_0.3.0_uk.md).

**User manual:** [English](docs/Manual_en.md) · [українською](docs/Manual_uk.md), including a guide to baking paths and recording host automation.

Version 0.1.16 smooths the start of the late tail, adds **Physical / Creative** modes with an Absorption scale and an RT60 target assistant, remembers Walls / Floors / Ceilings / Plates layer locks in projects and presets, and adds pan, zoom-to-cursor and fit-to-view to the 3D view. See the [0.1.16 release notes](docs/Release_0.1.16_en.md); older projects and presets still load. Version 0.1.15 extends the Energy analyzer to 48 / 64 / 96-cell grids and adds 0.5–120 dB colour range with Auto contrast. See the [0.1.15 release notes](docs/Release_0.1.15_en.md) and [analyzer guide](docs/Energy_analyzer_0.1.14_en.md). The background energy map offers source, height, component and octave-band selection. This includes positioned dry sound and the scene Outliner from 0.1.12, plus the 0.1.13 layout fixes; see the [editor guide](docs/Spatial_editor_0.1.12_en.md) and [preset exchange guide](docs/Presets_0.1.10_en.md). Experimental macOS Universal and Linux x86_64 builds use GitHub Actions; see the [cross-platform build guide](docs/Cross_platform_builds_en.md).

A physically based room reverb for **REAPER and other VST3 hosts** (Windows x64), built for scenes where
sources and the listener *move*: cars, fly-bys, games-style sound design, virtual rooms with many sources.

Instead of a fixed impulse response, Verb Room traces the sound through a room you draw (wall segments with
materials, floor/ceiling zones, lowered ceilings, doorways) and re-solves the geometry as the sources and the
listener move. Position and orientation of every source and of the listener are **automatable parameters**.

> Status: working alpha (0.8.0). Developed and tested on Windows 11 with REAPER. Only the VST3 format on
> Windows x64 has been tested in REAPER. Experimental macOS Universal and Linux x86_64 builds are provided by GitHub Actions and need host testing. The default Windows build requires AVX2/FMA; the portable CI builds do not. macOS test builds are ad-hoc signed, not Apple-notarized.

## What it does

- **Hybrid engine**: image-source early reflections plus a ray-traced late tail rendered by a partitioned FFT
  convolution (zero added latency), computed in 7 octave bands with air absorption.
- **Rooms from wall segments (2.5D)**: any polygon or open layout; each wall has its own material, a bottom and top
  (low walls, windows, doorways), pass-through (transmission loss per band) and roughness.
- **Floor and ceiling zones** with their own materials, openings in the ceiling, and **plates** — horizontal surfaces at
  their own height (bonnet, mezzanine, platform) that reflect from both sides and can let sound through.
- **Diffraction** around wall ends (also for walls that only attenuate, such as doors and glass), soft reflection edges,
  so the level changes smoothly when a source or the listener passes a corner.
- **Moving sources and listener** with Doppler (strength adjustable). Positions are smoothed between host blocks so
  irregular automation does not cause pitch wobble.
- **Many sources**: up to 32 sources and 64 engine points on up to 64 input channels. A source can be mono, stereo,
  LCR, quad, 5.0, 5.1, 7.1 or a ring of N channels, with a free position for each channel point.
- **Listener**: output layouts Mono, Stereo (ORTF / XY), LCR, Quad, 5.1, 7.1, 7.1.4 and a ring of N channels;
  microphone patterns (omni … figure-8) and a **human-ears** pattern with head shadow (mic radius = ear spacing).
- **Mix controls**: **Dry** mode (**Positioned / Fold down / Pass-through**), where Positioned preserves direct sound location, Fold down mixes each source's dry signal into the active layout, and Pass-through keeps the legacy equal-power *k* → *k* dry path. Output gain, early-reflection level, diffusion, Doppler strength,
  **tail level**, and automatable, combinable **Direct / Early / Tail Solo** with smooth switching.
- **Source mixer**: **Rows** and **Strips** views with dB-scaled Gain faders, wide L/R peak meters with peak-hold and **CLIP** reset, colour-coded **OUT 1–4** routing and bus peak meters, automatable Solo/Mute,
  input formats and assignments across up to 32 input buses, summing, spread and directivity. Existing tails decay naturally when a source is muted.
- **Shareable presets**: Save room creates a complete `.verbroom` file, including the scene, I/O setup, mixer and
  tail quality. Keep I/O retains the current source setup and output when trying another room. Legacy `.txt` scenes still load.
- **Tail quality**: Preview / Mix / Render profiles, manual ray budgets and bounded adaptive refinement, updated in the background without restarting the engine.
- **Decay tab**: seven octave-band energy-decay curves, estimated RT60 from T20, and an indication of extrapolated regions. Individual curves can be hidden for comparison.
- **Physical / Creative modes**: Physical (the default for new instances) plays the room as modelled; Creative applies the stored Early / Tail level, Doppler and Decay Low / Mid / High overrides. An Absorption scale (0.3–3.0) and an RT60 target assistant work in both modes. Projects and presets saved before 0.1.16 open in Creative and sound as before.
- **Energy tab**: modeled sound-energy coverage on a horizontal slice, with all audible sources or one group, seven octave bands, Direct/Early/Tail selection and adjustable tracing quality. Background Analyze/Cancel, hover values and an outdated-result indicator; analysis leaves the audio unchanged. Uses unit excitation and omni probes, without calibrated SPL or wave-mode analysis.
- **Editor**: plan, front, side and 3D views; wall/zone/box-select tools; undo; a room library with 10 starter rooms and
  two MotorSynth car cabins; layers (show / lock / hide walls, floors, ceilings, plates); repeated click steps through
  surfaces that overlap; optional input channel meters (numbered as in the host).
- **Scene organization**: Lock pan prevents accidental map movement. The Outliner selects, renames, hides and locks surfaces; Link/Unlink creates constructions that move together. Hidden surfaces remain acoustically active, and organization is saved with the scene.
- **Tail length that fits the room**: the late tail is made as long as the room needs (up to 20 s) and fades out smoothly, with conservative tail reporting to the host from startup.
- **Orchestra halls**: a chamber hall and a symphony hall (listener in the audience or on the conductor's podium) with the instrument groups at their real places and heights on stage risers; see `docs/Orchestra_presets.md`.
- **VSL Grand Hall**: two editable presets with audience and conductor positions, 32 stereo groups on 64 inputs,
  a faceted asymmetric outline, balconies and stage risers. [Ready-to-load presets](presets/) are included; instruments and samples are loaded separately.
- **CPU Mode**: **Full** (default), **Eco 1** and **Eco 2** drop the weakest early reflections to lower CPU use on slower computers.
- **IR export**: renders one 32-bit float WAV per engine point plus a text description of the room.

## Install (binary)

Get the package for your system from [Ko-fi](https://ko-fi.com/s/405ebacfcc) (this repository holds the source code, not the binaries). Then close the DAW, copy the entire `Verb Room.vst3` folder to `C:\Program Files\Common Files\VST3\`, then reopen the DAW
and rescan plug-ins if needed. A room is saved with the project; choose a library room again
after updating if you want the new defaults.

## Using it in REAPER

Insert one instance on a bus and send your sources to it. Each source takes the input channel(s) you set in
*Objects → First input channel*. With 30 sources of stereo pairs, put `Wind` on channels 21/22 in the send, and so on.
The built-in "MotorSynth" rooms expect the layout of the SBP MotorSynth2 routing scheme (see `docs/`).

For the 32-group VSL Grand Hall, configure 64 track inputs and disable Keep I/O when first loading the full setup.
Presets configure the plug-in; host sends, pin mapping and Vienna instruments are set up separately.

To share a room, use **Save room**, then **Open my library folder** and send the saved `.verbroom` file.
The recipient loads it through **Load from file ...**. New complete presets use format 2 and require version 0.1.12 or a later version supporting format 2. Older format 1 presets and project states continue to load.

## Build

Requirements: CMake ≥ 3.16, MSVC 2019+ (Windows), Git. JUCE 8.0.15 is a submodule.

```
git clone --recurse-submodules https://github.com/Bodzijun/sbp-verb-room.git
cd sbp-verb-room
cmake -S . -B build -DVERB_BUILD_PLUGIN=ON
cmake --build build --config Release
```

The plug-in is produced in `build/plugin/VerbPlugin_artefacts/Release/VST3/`.

Tests (each prints `all ... passed`; the paths depend on the CMake generator):

```
build\Release\rt_test.exe scenes                                  # engine: reflections, tail, diffraction, zones, plates...
build\Release\tail_regression.exe                                # sparse tails, orchestra presets, rates, block boundaries
build\Release\quality_test.exe                                   # RT60, adaptive budgets, Solo summation and ramps
build\plugin\VerbPluginTest_artefacts\Release\VerbPluginTest.exe  # plug-in, editor, state, car presets, channel order
build\plugin\VerbPluginStress_artefacts\Release\VerbPluginStress.exe
```

The timing checks in `rt_test` depend on how busy the machine is and can fail on a loaded system.

Portable-preset and VSL tests are also registered with CTest:

```
ctest --test-dir build -C Release -R "portable_presets|vsl_hall_presets|vsl_hall_tail" --output-on-failure
```

Before creating or changing scenes, read the [scene-authoring guide](docs/Scene_authoring_agents_en.md).

## Limits worth knowing

| | |
|---|---|
| Walls | 128 (reflection order 1, as the plug-in uses); 64 / 24 / 12 for orders 2 / 3 / 4 |
| Zones | up to 32 floor and 32 ceiling zones, 3–64 corners each; 8 plates in total |
| Sources / points / inputs / outputs | 32 / 64 / 64 / 16 rendered (host output buses up to 64 ch) |
| Diffraction | around vertical wall ends, up to three ends in a row |
| Human ears | head shadow and ear spacing only, no pinna filtering |
| IR export | static positions, no LFE |

Note for REAPER users with many input channels: the plug-in compensates for the channel reordering that JUCE applies
when a host describes a long bus as a run of VST3 speaker bits, so "input N" really is track channel N.

## License

Copyright (C) 2026 SBP. Licensed under the **GNU Affero General Public License v3.0** — see `LICENSE`.
Verb Room is built with [JUCE](https://juce.com) 8, used under its AGPLv3 option. If you distribute a build you must
make the corresponding source available under the same license.
