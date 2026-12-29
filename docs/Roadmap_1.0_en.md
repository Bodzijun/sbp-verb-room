# Verb Room — road to 1.0

*Status: draft for discussion, November 2026. Nothing here is a promise of dates.*

Verb Room is a free, open-source (AGPL-3.0) room reverb for VST3 hosts. You draw a room, put sound sources and a
listener into it, and the plug-in computes how that room sounds at that spot — and keeps recomputing while things move.
This page explains how it works, what makes it different, where it is going, and how you can help.

## How the engine works

The plug-in does not play back a recorded impulse response and does not use a "hall" algorithm with decay knobs.
It simulates sound propagation in the geometry you give it, separately in seven octave bands (125 Hz – 8 kHz):

1. **The room** is a set of wall segments with heights, floor and ceiling zones, and horizontal plates (a table, a
   balcony, a car bonnet). Every surface has a material: absorption, scattering and sound transmission per band.
2. **Direct sound and early reflections** are found exactly, with the image-source method: for each source and each
   microphone the engine finds the mirror paths, checks that nothing blocks them, and plays each path as its own
   delay with its own filtering. Sound that passes through a thin wall is attenuated by that wall; sound that goes
   round a wall end is diffracted.
3. **The late tail** is ray-traced: thousands of rays are followed through the room, their energy is collected at the
   listener over time, and the result becomes the reverberant tail. The tail is rendered by a zero-latency
   convolution and is re-traced in the background when the scene changes.
4. **Movement is part of the model.** Positions and directions of every source and of the listener are automatable
   parameters. Path delays glide, so Doppler is the physical one, not an effect added on top.

Up to 32 sources (mono to 7.1, each channel with its own position) feed one room; the listener can be anything from
mono to 7.1.4, with microphone patterns or a human-ears model.

## What is different from other reverbs

| | Algorithmic reverb | Convolution reverb | Verb Room |
|---|---|---|---|
| Where the sound comes from | a designed network of delays | a recording of one place | a simulation of the room you drew |
| Source and listener position | pan / width / "distance" controls | fixed at recording time | real positions, per source, automatable |
| Many sources in one space | each gets the same reverb | each gets the same reverb | each gets its own reflections and its own share of the tail |
| Obstacles, doors, a second room | not modelled | whatever was recorded | modelled: occlusion, transmission, diffraction |
| Changing the room | turn knobs | load another file | move a wall, change a material |
| Movement | not modelled | not possible | paths follow the movement, physical Doppler |

Two modes keep this honest: in **Physical** the room sounds as modelled and the "taste" controls are locked;
**Creative** unlocks the overrides (decay per band, early/tail level, size, pre-delay, width, ducking, freeze).

It also shows you what it computes: reflection paths in the viewport, decay curves per band, and an energy map of
the room.

**What it is not (yet).** The geometry is 2.5D (vertical walls, horizontal floors, ceilings and plates). It is
geometrical acoustics: there are no low-frequency room modes. The tail is a statistical estimate. Big scenes are heavy
on the CPU. It is alpha software developed and tested mainly in REAPER on Windows; macOS and Linux builds exist but
need testers.

## Where we are

**Latest release: [0.8.1](Release_0.8.1_en.md)**, with the Windows x64 package verified locally. The macOS Universal and Linux x86_64 packages require CI. Previous release: [0.8.0](Release_0.8.0_en.md). Downloads are posted on the project's [Ko-fi page](https://ko-fi.com/s/405ebacfcc).

- **A new interface:** resizable, with a 3D room editor, material inspector, dimensions and scale, outliner, decay
  curves, energy map, timeline azimuth keys, interactive modulation editor, collapsible inspector sections, About dialog with built-in update notifications, **Rows | Strips** Sources mixer with L/R peak meters, session-only header **A/B compare**, **Per-Stem IR Export**, and a CPU load meter. The classic interface stays available. On macOS the web UI was first released in 0.2.0 and needs testers on 0.2.1–0.7.0.
- **Stem buses and Dry Fold down:** four output stem buses (`Out 1–4`) with shared Duck, Motion-EQ, and Freeze for exact stem summation, up to 32 auxiliary input buses (`Sources`–`Sources 32`), and **Dry Fold down** mixing dry sources into the active output layout while keeping legacy projects in **Pass-through**.
- **Movement paths:** draw a path for a source or the listener and automate one position parameter. Path timing
  (start / end, per-point time, easing), laps and closed paths, groups that move together, orientation (along the path
  or looking at another object, also between moving objects), a timeline panel, and **baked tails** along a path that
  are computed in the background.
- **Motion (0.4.0):** a separate switch beside **Physical / Creative** that adapts the late tail in real time as sources and the listener move, with no Bake step.
- **Path shapes and wander (0.4.0):** eight parametric shapes (Circle, Ellipse, Figure-8, Square, Rectangle, Triangle, Star, Spiral), **Endless** closed paths driven by the host transport, a shared random **Path wander**, and **Link to path** followers with local offsets.
- **Trigger zones and MIDI out (0.4.0):** up to 16 box or polygon zones with soft edges and hysteresis feed the modulation matrix and `Mod Out 1–16`; modulation routes can send MIDI notes, CC and keyswitches from a declared VST3 MIDI output.
- **Echo Portals (Preview, 0.5.2):** up to 8 directional echo reflectors for cliffs, treelines and facades; plus Decca Tree and Spaced AB microphone arrays and outdoor starter presets.
- **Spatial modulation (0.6.0):** **Height above floor**, **Angle off-axis**, **Source-to-source distance** and **Direct occlusion** drivers, and **Portal level Δ**, **Out bus level Δ** and **Directivity amount** targets. The directivity converter is included in the Windows, macOS and Linux packages.
- **FX portal (Preview, 0.6.1):** Echo and Dispersion are switchable modules with ordering and optional Build-up. Pitch and Reverse are candidates for future FX portal modules.
- **Done in 0.6.2:** Undo of orientation from any editor (WebView, Classic, or host Undo); fewer block-time spikes on bus/route switches; Windows static CRT (`/MT`) with no Visual C++ Redistributable required.
- **Scene States (Preview, 0.7.0):** real-time room material transitions along **Scene State 1** (`st1`, up to 3 keys, up to 32 group or material overrides per key, Linear/Smooth interpolation, `Min transition` slew, correlation-compensated tail blending with 100 ms collapse back to 1× CPU, live direct/early/diffraction blending, shared 256 MB memory budget), built-in demo room **Studio door (Scene States, Preview)**, opaque wall curtain presets and **Open aperture**, **Scene State 1–4** host parameters, global Creative modulation target **Scene state Δ**, and WebView contract 1.6.
- **Done in 0.7.5:** **Link to path** can now follow the **Listener** (first person): a source follows the Listener's path with its own Forward / Left / Up offset, with **Forward** taken from the direction of travel or from the Listener's view (Yaw); WebView contract 1.7. The tail is also traced faster (up to 1.7× on our machine for the trace itself, rebuilds after edits are quicker). The tail's bit-for-bit hashes changed (the sound did not).
- **Done in 0.8.0:** **CPU Mode** (**Full** / **Eco 1** / **Eco 2**) for slower computers; cheaper early reflections in **Full** with identical output on our regression scenes; a lighter audio block when a room change is taken over and during Motion tail hand-overs; touching door segments count as one opening in Motion; a restored state is no longer overwritten by room defaults.
- **Done in 0.8.1:** Motion follows a listener walking through two openings (a corridor, a chain of three rooms, two doors to the outside, a door and a window) with a pose graph built in the background and its progress shown; the work after ray tracing runs in parallel; an occasional silent audio block is fixed.
- **Ambisonics:** AmbiX output in 1st, 2nd and 3rd order.
- **Source directivity** from user-supplied data files, profile folders and aiming.
- **New creative controls:** Size, Pre-delay, Stereo width, Ducking, and a Freeze that really holds the tail.
- **Engine fixes:** a sealed room is now really sealed (no sound leaking through closed corners or through walls into
  the tail), correct tail level near walls, bounded real-time cost of the diffraction search, a smoother late tail.
- **Position automation through silence:** an optional "keep processing" setting.

![The new interface (in testing): energy map of a symphony hall, decay curves per band, room size](images/new_ui_main_energy.png)

*The new interface (in testing): energy map of a symphony hall, decay curves per band, room size.*

![3D view with reflection paths from the engine, the listener settings and the source list](images/new_ui_main_3d_rays.png)

*3D view with reflection paths from the engine, the listener settings and the source list.*

![Room editor: a selected wall with its length, height and material](images/new_ui_edit_room.png)

*Room editor: a selected wall with its length, height and material.*

## What comes next

No dates. The order may change.

- **0.8.2 — doors done properly:** making and setting up doors and windows without extra steps.
  - A **Door / Window** tool: click a wall and set the width (by dragging or as a number). The wall splits into segments, pieces below and above the opening are added from the heights for windows and doors, the opening gets its material at once (**Open aperture**, wood, glass, curtain), and the same step can create an open / closed Scene State.
  - A door state block in **Selected**: the **Closed** and **Open** materials side by side, with no switching between tabs; by default a change applies to the selected door only, and everything it affects is highlighted in the view. Every door gets its own state label, not one label per material.
  - Protection from small misalignments when a room is rebuilt by hand: nearly aligned corners are straightened (or the opening tolerance gets wider), and the **Unavailable** status says what to fix and where.
  - Renaming constructions, groups and single objects right in the **Room outliner** (double-click or F2); doors and windows are marked there as doors and windows, not as plain walls.
- **0.9:** more general room layouts for Motion (longer chains and loops of rooms), several Scene State axes, multi-anchor Motion and the Listener zone (variant 1).

Under consideration (not promised, not in the plug-in yet):

- **Directivity editor** inside the plug-in, between 0.8 and 0.9 or in 0.9.
- **Low-frequency room modes:** research in 0.9, a decision for 1.0.
- **FX portal modules**, added one at a time in minor releases: **Pitch** (a gravity zone), **volume modulation** (a vibration zone) and **Reverse**.
- **Spatial swarm:** many sources moved by forces on top of Motion.

## Road to 1.0

We would like to call the next major version 1.0 when the following is in place. Order may change.

**1. Movement that sounds right (largely done in 0.2.0)**
- Smooth changes while the listener or a source moves; one accurate update when it stops.
- Soft shadow edges for reflected sound and for horizontal edges (a bonnet, a table), so sound does not appear in steps
  when you come round a corner.
- Smooth hand-over of reflections where surfaces meet (a bonnet joined to the body, wall corners).
- Repeatable offline render: two bounces of the same project are identical.
- Movement paths: draw a path for a source or the listener in the viewport and automate one "position on path"
  parameter instead of X/Y/Z separately (requested by a tester). **Done in 0.2.0**, together with pre-computed
  ("baked") tails along a path, timing, groups and orientation.
- Turning an object by hand (Manual orientation) no longer breaks a bake. **Done in 0.2.2**, for group bakes and for recorded
  passes: for Manual objects the baked table no longer requires an azimuth match (position still has to match). The
  direct sound and the early reflections follow the live azimuth; the baked tail keeps the azimuth it was baked with.
- **Done in 0.5.3.** Timeline Follow DAW and Linked / Independent editing, multi-turn azimuth keys, path-marker gestures for DAW automation, and Capture DAW pass for Bake. Live freehand motion capture into a path remains planned.
- **Done in 0.3.0.** Azimuth keys on the timeline: a strip for the azimuth of each object next to its movement strip, locked to the same
  position axis and the same table. Add keys anywhere and set the angle on a key with a slider or by turning the object
  in the scene editor. Keys support hold and easing (shortest arc across ±180°). The azimuth is then known in advance and baked with the path, so
  the baked tail follows the turn as well.
- Still to do: orientation of objects at sharp path corners, and more tests with other hosts.

**2. Lower CPU for big scenes**
- **Done in 0.6.0.** Static Motion reuses its acoustic calculations while a pose does not change, early-path solving does less repeated work, and input gathering reads each input once. The output stays bit-identical.
- **Partially done in 0.6.2.** In-place stem bus rerouting, balanced active-partition FDL slicing, pre-sliced legacy IR swaps and Motion Tail handovers, and a vectorized E4a handover feed cut transition spikes on bus/route switches (38–46 ms → 6–9 ms in Windows measurements). Steady-state 96 kHz 4-group AmbiX3 with 8 Echo portals remains above block budget.
- **Planned after 0.8.0 — NUPC & hybrid tail:** non-uniform partitioned convolution (NUPC) and a hybrid tail (ray-traced beginning, efficient feedback delay network for the long end) to reduce CPU in heavy multichannel and 96 kHz scenes.
- **Partly done in 0.8.0 — slower CPUs:** a manual **CPU Mode** (**Eco 1** / **Eco 2**) drops the weakest early reflections, and **Full** mode computes early reflections faster with identical output (mean block time about 6–10 % lower on performance cores for our 27-group test scene with Decca and ORTF).
- **Still planned — slower CPUs:** further SIMD work and a lower cost of direct and early reflections (in big scenes they take more than half of the block time), and a block-cost regression test built on a user's scene.

**3. More automation**
- Automatable reflection controls (absorption per band, scattering).
- **Done in 0.3.0.** A position automation range that fits the room: under **Edit room → Scene → Automation range**, **Fit to scene** fits the bounds to walls, zones, active sources, listener, and path/look-at points plus margin (alongside manual Min/Max fields, dotted viewport frame, confirmation prompt, and **Reset (±200 m)** in one Undo step).
  The `±200 m` (Z `0–30 m`) default stays as it is, so old projects keep sounding the same.
- **Done in 0.3.0.** `Mod Out 1…16` host output parameters (`mo1…mo16`, indices 283–298) to drive parameters in other plug-ins (e.g. REAPER `Link from FX parameter`) from smoothed modulation curves (`Host out` / `Host output only`).
- **Done in 0.7.0 (Preview):** **Scene States** along **Scene State 1** (`st1`; `Scene State 2–4` reserved for future multi-axis support) — assign material overrides per surface group or base material across up to 3 keys, automate from the host, or modulate via **Scene state Δ** in Creative mode. Multi-axis states and full per-band parameter automation remain for later releases.

**4. More realism**
- Instrument and loudspeaker directivity from user-supplied data files (**done in 0.2.0**).
- Ambisonics output: **AmbiX up to 3rd order is in 0.2.0**; binaural output is still to come.
- Directivity profiles act on the direct sound and the early reflections. The late tail treats every source as
  omnidirectional; a directional tail is not planned for 1.0.
- **Done in 0.2.3**. Ambisonics normalization option. Choose SN3D (default), N3D or FuMa.
- **Done in 0.2.3**. Ambisonics output level. Choose 0, −3 or −6 dB.
- Low-frequency room modes (under consideration: research in 0.9, a decision for 1.0).
- **Planned for 0.9 — multi-anchor Motion and Listener zone (variant 1):** several listener anchors in Motion and acoustic listening-zone support, both before 1.0. The extended continuation of the Listener zone is planned **after 1.0**.

**5. Easier room drawing**
- A box primitive: a closed body with clean joints for car bodies, columns, furniture.
- Edge extrusion in the editor (slide, then extrude), so surfaces share edges by construction.
- An auto level button and a wider output range for quiet listener positions in big halls.
- **Done in 0.2.2:** a Randomize button next to the Clutter seed; auto-link of corners when a whole wall is moved; in the
  Sources panel, a Sum button for each source, "All formats…" for the channel format of all sources at once and Sum on or
  off for all of them at once.
- **Done in 0.2.3**. Corner snapping while dragging and Join corners to close small gaps.
- After 1.0: full 3D meshes with sloped surfaces.

**6. Product basics**
- The new interface on macOS (first release in 0.2.0) and Linux; stable automated tests on all three platforms.
- Installers, signing, a manual, more ready-made rooms.
- Other plug-in formats (CLAP, AU) if there is demand.

**7. Creative tools (candidates after the basics above)**
- **Motion modulation (Done in 0.3.0 for 11 drivers and 8 sound targets + Host output only):** a Creative-mode matrix that lets movement drive sound. Implemented drivers: distance to listener, to a point, or to the nearest wall, azimuth, elevation, X/Y/Z, 3D speed, radial speed, and path position, plus (0.4.0) **In zone**, **Zone index** and **Distance to zone** from trigger zones; implemented targets: source gain, LPF/HPF, low/high shelf, Early/Tail level, Wet/dry mix, and `Host output only` (via `Mod Out 1–16`), with multi-segment curves and attack/release smoothing. **Done in 0.6.0:** **Height above floor**, **Angle off-axis**, **Source-to-source distance** and **Direct occlusion** drivers, plus **Portal level Δ**, **Out bus level Δ** and **Directivity amount** targets. **Doppler amount** is deferred. **Width** and **Duck** remain planned modulation targets.
- **Path wander, trigger zones and MIDI out (done in 0.4.0).** See *Where we are*. A swarm of many voices and zone-triggered one-shots beyond MIDI notes remain candidates.
- **Path LFO and orbits (Path LFO done in 0.3.0):** an LFO (`0.05–8 Hz`, Sine/Triangle/Saw/Square/Smooth random) modulates path position with transport sync, edge warning, and **Keep inside path** while preserving baked tables; host-tempo sync, orbits round the listener, and a Doppler speed limit remain planned.
- **Animated geometry:** doors, hatches and walls that open and close on the timeline (transmission, height and
  position as automation), tied to the material automation slots above.
- **Spatial swarm** (under consideration): many sources moved by forces on top of Motion (spreading, gathering, gravity,
  fluctuation), repeatable from a seed, up to 32 sources with one shared tail. Granular processing of the audio itself is
  not planned.
- **Reactive room:** the level of the input sound drives the size, absorption or position of an object.
- **Coupled volumes:** the tail of the next room heard through a door.
- **A learned tail denoiser (research):** a small model that cleans the noisy tail estimate from few rays, to speed up
  Preview and Mix; Render keeps the full ray tracing as the reference.

## How you can help

- **Test and report.** Other hosts than REAPER, macOS and Linux, large sessions, odd buffer sizes. A bug report with
  the `.verbroom` preset attached is worth ten without.
- **Share rooms.** Presets of real or imagined spaces; measured rooms to compare the model against are especially
  welcome.
- **Tell us what you need.** Feature requests in the issues decide the order of this roadmap — the material
  automation item above came from one.
- **Contribute.** The engine is plain C++17 with tests; the interface is plain JavaScript. Build instructions are in
  the README.
- **Support development.** Verb Room is written by one person together with AI coding agents. The agents write and
  test most of the code, and their usage limits are the main thing that slows the project down: work regularly stops
  for hours until a limit resets. Donations go to agent credits, which translate directly into fixes and features.
  Donate: [ko-fi.com/bohdan_sbp](https://ko-fi.com/bohdan_sbp).

Questions and ideas: GitHub issues of the project.
