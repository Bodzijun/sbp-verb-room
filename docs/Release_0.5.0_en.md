# Verb Room 0.5.0

[Українською](Release_0.5.0_uk.md) · [User manual](Manual_en.md)

## What's new

- **Output stem buses (`Out 1–4`)** let you route each source to one of four matching output buses (`Out 2–4` start disabled so existing 1-in/1-out projects stay unchanged). Shared Duck, Motion-EQ, and Freeze capture across groups keep the stem sum equal to the full mix; sources assigned to a disabled host bus fall back to `Out 1`.
- **Up to 32 input buses (`Sources`–`Sources 32`)** share the 64-channel input budget so multi-source setups can keep a stereo bus width in hosts such as REAPER without expanding every stem bus.
- **Dry Fold down mode** mixes each source's dry signal into the active output layout (stereo, surround, or AmbiX `W`) according to source format, Gain, Mute, Solo, and assigned `OUT 1–4` bus with a 10 ms crossfade. New instances start in **Fold down**; saved projects and presets from earlier versions open in **Pass-through** bit-identically.
- **Redesigned Sources mixer** adds a **Rows | Strips** toggle (remembered in user preferences), `−60…+12 dB` Gain/peak scales with an emphasized `0 dB` mark, wide stereo L/R peak meters with peak-hold and **CLIP** reset, colour-coded **OUT 1–4** selectors with `Shift`/`Ctrl` batch assignment in one Undo step, and always-visible **OUT 1–4** bus peak meters.
- **Unified Dry control and cleaner layout:** **Positioned / Fold down / Pass-through** now live in one synchronized segmented control in **Sources** and **Mix → Output**, with **Peak / Smooth** in the meter header and long explanatory text moved into tooltips.
- **Update notifications:** Verb Room checks `latest.json` from a background C++ thread (24-hour cache, no browser requests, no telemetry, opt-out via UI toggle or `VERB_NO_UPDATE_CHECK=1`), highlights the **About** button in amber when a newer release exists, and adds an **Updates** section inside **About**.

## Compatibility

New settings use optional project state and `.verbroom` fields (`stem` on sources and `dryFoldDown` on output). Existing projects and presets load with their previous **Pass-through** and single-bus behavior when these fields are absent. The first 283 APVTS parameters keep their indices, **Mod Out 1–16** stay on indices 283–298 (299 plug-in parameters, plus wrapper Bypass at index 299 in VST3).

In settled `0.4.0` to `0.5.0` Windows VST3 impulse comparisons, `legacy` and `Path + azimuth keys` matched bit-identically (384,000 float samples total), and the remaining five scenes passed within `1.12e-8 FS` (`COMPAT 0 failures`). Saved `0.5.0` project states also passed round-trip impulse reload checks within tolerance (max diff `<= 3.73e-9 FS`, `|dE| <= 9.21e-9 dB`, `0 failures`):

| Case | Channels | Samples | Different samples | Max diff | Energy diff (`dE`) |
| --- | --- | --- | --- | --- | --- |
| `default` | 2→2 | 192,000 | 80,138 | `2.79e-9 FS` | `9.21e-9 dB` |
| `legacy` | 2→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `VSL Grand Hall` | 64→2 | 192,000 | 155,985 | `6.98e-10 FS` | `5.41e-9 dB` |
| `AmbiX3` | 16→16 | 1,536,000 | 590,869 | `1.12e-8 FS` | `6.10e-10 dB` |
| `Path + azimuth keys` | 2→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `Modulation` | 2→2 | 192,000 | 75,573 | `1.86e-9 FS` | `5.91e-9 dB` |
| `Wide AmbiX3` | 64→64 | 6,144,000 | 2 | `1.16e-10 FS` | `-2.34e-13 dB` |
| Round-trip: `default` | 2→2 | — | — | `2.79e-9 FS` | `9.21e-9 dB` |
| Round-trip: `VSL Grand Hall` | 64→2 | — | — | `0 FS` | `0 dB` |
| Round-trip: `Zones + MIDI + linked rig` | 2→2 | — | — | `3.73e-9 FS` | `-8.23e-9 dB` |

## Known limits

- Multi-output VST3 routing on audio effects depends on the host. In REAPER, enable auxiliary inputs/outputs in Pin Connector (set `Plug-in bus size = 2` for stereo pairs so buses stay 2-channel within the 64-channel input and output budgets). Hosts that ignore auxiliary effect outputs (such as Cubase insert tracks, Ableton Live, Bitwig, or Logic Pro AU) can still render stems sequentially with Source **Solo**.
- Running multiple active `Out` buses with wide multichannel layouts (`7.1.4` or `AmbiX3`) and many sources increases CPU load; the UI shows a warning when the configuration is heavy.
- Channel-by-channel RMS/peak/clip on every channel of `Out 2–4` and per-stem IR export are deferred to a later release.
- The classic editor does not expose the **Rows / Strips** mixer, **Dry Fold down** selector, or **Updates** UI (Linux builds ship the classic editor only). CMake applies the JUCE 8.0.15 stem bus patch automatically (`docs/JUCE_patch_notes.md`).

## Test status

The Windows x64 release build was verified with automated web tests (`check:schemas`, Playwright Chromium suites), C++ headless engine/processor suites, and JUCE VST3 host smoke tests (`web`, `g8-host`, `wide-host`, `midi-bus`), plus `0.4.0`-to-`0.5.0` impulse comparison. Manual end-to-end testing of the final `0.5.0` package in REAPER and on real macOS and Linux machines remains open. Ships as VST3 builds only.
