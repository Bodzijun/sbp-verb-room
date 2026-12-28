# Verb Room 0.8.1 user manual

[Українська версія](Manual_uk.md)

## Contents

1. [What Verb Room is](#overview)
2. [Quick start in REAPER](#quick-start)
3. [Interface tour](#interface)
4. [Rooms and materials](#rooms) · [Outdoor spaces](#outdoor-spaces) · [Scene States (Preview)](#scene-states) · [Motion through two openings](#motion-openings)
5. [Sources, the listener, and outputs](#sources) · [Signal routing at a glance](#signal-routing)
6. [Controls and modes](#controls) · [Stems workflow](#stems)
7. [Movement and paths](#movement) · [Motion modulation](#motion-modulation) · [Trigger zones](#zones)
8. [Baking explained](#baking) · [Decision table](#bake-decision) · [Workflows](#bake-workflows) · [Statuses](#bake-status) · [Examples](#bake-examples) · [FAQ](#bake-faq)
9. [Presets and sharing](#presets)
10. [Settings and performance](#performance) · [CPU Mode](#cpu-mode) · [Slower CPUs](#slow-cpu)
11. [Troubleshooting and known limits](#troubleshooting)
12. [Reporting problems](#reporting)
13. [Glossary](#glossary)

<a name="overview"></a>

## 1. What Verb Room is

Verb Room is a VST3 reverb that models sound in a room you draw, with sources and a listener you can move. **Physical** plays the modeled room and **Creative** adds controls for shaping its sound. Version 0.8.1 is a working alpha for Windows x64, macOS Universal (Apple silicon and Intel), and Linux x86_64 (classic interface only). Check the [project download page](https://bodzijun.github.io/sbp-verb-room/) for packages and the [cross-platform build guide](Cross_platform_builds_en.md) for experimental CI builds.

<a name="quick-start"></a>

## 2. Quick start in REAPER (10 minutes)

Close the host before installing or replacing the plug-in. Copy the entire **Verb Room.vst3** bundle to the appropriate directory.

| Platform | VST3 folder |
| --- | --- |
| Windows | `C:\Program Files\Common Files\VST3\` |
| macOS | `~/Library/Audio/Plug-Ins/VST3/` for your account or `/Library/Audio/Plug-Ins/VST3/` for all users |
| Linux | `~/.vst3/` |

1. Open REAPER, rescan VST3 plug-ins if needed, and add **Verb Room** as an FX on a new track. Use a separate bus so you can route one or more dry tracks into the room.
2. Set the room track to **2 channels**. In the FX Pin Connector, map the main input bus `Sources` and the main output bus `Out 1` to track channels 1–2. Leave the stem buses `Out 2–4` disabled for this first pass.
3. Load a small room preset and select Source 1 in **Sources**. For a mono clip, set **Format** to **Mono** and **In** to `1`, then send the clip to channel 1 of the room track. Disable the clip track’s master/parent send to hear only the room track.
4. Place the source and **Listener** apart inside the room. Choose **Stereo (ORTF)** or **Stereo (XY)** in **Settings**, play the clip, and check the source and **OUT 1** meters. New instances use **Dry → Fold down**, which mixes each source’s dry signal into the active output layout. Adjust **Mix**, or choose **Dry → Positioned** or **Dry → Pass-through**. See [Controls and modes](#controls).
5. For stereo pairs, set `Plug-in bus size = 2` and enable the extra input buses in the Pin Connector. Set **Format** to match the send and **In** to its first input channel. For consecutive stereo pairs, **In** `1` uses `Sources` and **In** `3` uses `Sources 2` (up to 32 buses and 64 input channels). For stems, enable `Out 2–4` in the Pin Connector and assign **OUT 1–4** per source. A source assigned to a disabled output bus plays through `Out 1`. See [Signal routing at a glance](#signal-routing) and [Stems workflow](#stems). For a 32-group VSL preset, set **64 track channels**, map all 64 input pins, turn off **Keep I/O**, load the preset, and create the sends.

The steps below use the new interface. Windows needs **WebView2 Runtime** for it, and macOS uses system WKWebView. **Theme → Classic UI** switches editors. In the classic editor, **New UI** appears when the platform supports it. Launch the host with `VERB_UI=classic` to force the classic editor. See the [interface switching notes](Release_0.2.0_en.md).

<a name="interface"></a>

## 3. Interface tour

![Main page with the room in 3D, reflection rays, and the control rack](images/manual/room-overview.png)

*Main page in the plug-in. The viewport is on the left and the selected object and sound controls are on the right.*

- **Header.** The room preset menu shows the current room. **Save**, **Load file**, and **Export IR** (with the adjacent **▾** options menu for **Per point (flat)**, **Per point by stem folders**, **Per stem mix WAV**, and stem filter **All / Out 1–4**) handle preset and impulse-response files. The arrow buttons undo and redo edits, and **A / B / A→B** provides session-only instant A/B snapshot comparison across rooms, microphone arrays, and mix settings (`A` and `B` stay local to the session and are not saved in DAW projects or `.verbroom`). **Physical** and **Creative** change how the sound controls are applied. **Theme** holds editor preferences, **About** (also available in **Edit room**) highlights in warm amber when a newer version is available and opens a dialog with an **Updates** section (automatic 24-hour checks via C++ with **Check automatically** opt-out, **Check now**, **Download**, and `VERB_NO_UPDATE_CHECK=1`, with no browser requests or telemetry), build version, recent highlights, quick tips, voluntary support options, and project links, and **Edit room** opens the geometry editor.
- **Viewport.** Switch among **Plan**, **Front**, **Side**, and **3D**. Use Plan for horizontal positions and Front or Side to check heights. The **Navigation** menu has **Frame all**, **Frame selection**, **Lock pan**, and, on Main, **Lock Main viewport**. If a drag has no effect, check the locks.
- **Overlays.** **Energy** opens the energy-map controls. Choose a source, slice height, octave band, and Direct/Early/Tail components, then analyze. The map estimates modeled coverage on that slice and leaves the audio unchanged. **Rays** shows direct/reflection paths. The **Helpers** and **Objects** menus show or hide the grid, names, **Paths** (movement curves and nodes), **Zones** (trigger zones), **Clutter** (placed obstacles), and more; see [Preview visibility](#preview-visibility). See the [Energy analyzer guide](Energy_analyzer_0.1.14_en.md) for map interpretation.
- **Inspector and macro strip.** Select the source or listener to see position, orientation, and movement controls. The strip below the inspector contains **Size**, **Absorption**, **RT60 target**, **Predelay**, **Stereo width**, and **Output**.
- **Tabs.** **Decay** shows the seven modeled decay curves and the three creative decay controls. **Sources** is the input rack (**Rows | Strips**), handling channel assignment across `Sources`–`Sources 32`, **OUT 1–4** stem routing, source and bus peak meters, and the **Dry** selector. A source assigned to a disabled output bus plays through `Out 1`. **Mix** holds early/tail levels, diffusion, Doppler, wet/dry mix, makeup, and ducking. **Modulation** configures motion-driven modulation routes and shaping curves (Creative mode). **Settings** holds output layout, microphone controls, tail quality, and host-related options.

![Edit room page with the drawing tools, geometry, and inspector](images/manual/edit-room.png)

*Edit room in the plug-in. Use the tool rail to draw and the inspector to set surface properties and materials.*

**Edit room** has geometry tools, layer buttons, the **Outliner**, and an inspector. Select a surface to edit it, or choose **Scene** for room-wide settings. **Done** returns to the main page. Edits update the engine as you make them. The Outliner organizes surfaces by name and lets you select, hide, lock, and link them. Hidden surfaces still affect the sound. Surface links in the editor move geometry together. Movement **Groups** control the motion of sources and the listener.

<a name="preview-visibility"></a>

### Preview visibility

The preview toolbar groups its switches into three drop-down menus. They only change what is drawn: the sound, the scene, saved projects, and Scene State 1 are never affected.

- **Navigation.** **Frame all**, **Frame selection**, **Lock pan**, and, on the Main page, **Lock Main viewport**. A dot on the menu button shows that a lock is on.
- **Helpers.** **Grid**, **Scale bar**, **Info text**, **Names**, **Orientation** (heading ticks and pattern marks), **Height lines**, the **Ray order** (**Direct**, **+1st**, **+2nd**) used by **Rays**, and, in Edit room, the **Perspective inset**.
- **Objects.** **Sources**, **Listener**, **Paths**, **Zones**, **Clutter**, **Portals**, **Scene State labels** (the "Group · state" badges), and **State tint** (the colour, hatching, and open-door drawing that follow Scene State 1), plus **Receivers** to show the microphone array to scale.

Open a menu and click an item to switch that layer. The menu header shows how many layers are hidden (for example **Objects · 2 hidden**), the same number appears as a badge on the menu button, and **Show all** switches the whole menu back on. A menu opens over the preview and never moves the layout. Click outside it, press **Esc**, or change the page or view to close it. The keyboard works too: **Enter** or **↓** opens a menu, **↑ ↓ Home End** move, **Space** or **Enter** switches an item, and **Tab** leaves.

Selected or edited items stay visible even when their layer is off: a selected source or Listener, a source or path being drawn or edited, a selected zone (or every zone while a zone tool is active), a portal being edited, and the tint and labels while you edit a Scene State key. **Energy**, **Rays**, and **Mod** stay on the toolbar. The layer switches are remembered per user in the plug-in preferences, not in the project or in `.verbroom` files. Every layer is visible by default, so old projects look the same as before.

<a name="rooms"></a>

## 4. Rooms and materials

For an enclosed room, start in **Plan**. Use **Draw rectangular room** to drag opposite corners, or **Add wall** to click the two ends of each segment. With **Auto-link corners** on, the next segment starts from the previous corner. Double-click to close the chain, or use Escape or right-click to end it.

Draw a patch with **Add floor zone** or **Add ceiling zone** by clicking its vertices and pressing Enter. These zones give areas of the base surfaces their own material. Use **Add raised plate** for a horizontal surface at its own height, such as a platform or canopy. Plates can reflect from both sides. Check the wall's bottom and top heights and the plate's height in the inspector and in **Front** or **Side**. In **Scene → Room**, set the base floor and ceiling and the room height. **Open sky (no ceiling)** is available for an intentionally open layout.

**Snap step** controls grid spacing for drawing and dragging individual corners. **Auto · follows grid** uses the visible grid step, a fixed step gives repeatable dimensions, and **Off** turns off the grid snap. Typed coordinates are exact. Use **Walls**, **Floors**, **Ceilings**, and **Plates** to cycle a layer through shown, locked, and hidden while editing.

Select a surface and use **Material** and its catalog to choose a starting material. Absorption is the fraction of energy absorbed in each of seven octave bands (125, 250, 500, 1,000, 2,000, 4,000, and 8,000 Hz). Transmission loss (TL) describes how much sound is lost passing through the material. A lower TL means more sound passes through. Pick a material appropriate to the intended surface and inspect its transmission before using it on a solid exterior wall. Material changes affect the sound and the bake.

In **Scene → Clutter**, set **Material** (`Furniture clutter` by default, or presets such as **Tree bark**), **Count** (`0–100`), **Min length** / **Max length**, **Min height** / **Max height** (up to `20 m` / `25 m` for tall trunks and columns), and **Min TL** / **Max TL** for the generated obstacles. With the same scene and settings, **Seed** reproduces their placement. **Randomize** changes the seed. **Source clearance** keeps space around sources and the listener. Use the **Clutter** overlay to see the generated obstacles. In **Scene → Air**, set **Temperature** in °C and **Humidity** as relative humidity. The engine models air absorption across the same seven octave bands.

If a room is meant to be closed, check that every perimeter endpoint meets the next, including the last and first, without duplicated, crossing, or zero-length walls. Check the ceiling and look for unintended openings or wall height gaps. Inspect all source points and the listener above any platform and below the ceiling. An unjoined perimeter can make baking slow. Compare the response to a short impulse, check the decay and any abrupt changes, and reload the saved preset to confirm the result. See the [scene-authoring guide](Scene_authoring_agents_en.md).

### Joining corners

**Auto-link corners** moves already joined wall ends together when you drag a wall or a corner. In **Plan**, select a wall and drag an end near another visible corner to snap onto it. A wall or selection snaps when one of its moving wall ends approaches a stationary corner. The square marks the target and the preview shows the resulting geometry. The corner magnet works with **Snap off**. Hold Alt to bypass snapping, and use one Undo to restore the drag.

In **Scene → Room**, **Open corners** counts groups of wall ends with gaps under 10 cm. Choose a tolerance of 1, 5, or 10 cm and click **Join corners** to close those gaps in one edit. Gaps can leak sound and slow down **Bake path**. A locked wall can anchor a join. The command skips groups with conflicting locked ends, excessive spread, or a wall that would collapse. It repairs wall ends only. T-junctions along a wall and zone vertices require manual edits.

### Automation range

By default, host position automation parameters (`s1x..s32z` and `lx..lz`) span `−200…200 m` on X/Y and `0…30 m` on Z. For small or off-centre rooms you can narrow this per-instance range in **Edit room → Scene → Automation range** without changing parameter IDs or internal physics in metres:

- **Fit range beside Pose:** While the default ±200 m X/Y range is active, click **Fit range** beside the source or listener Pose, then click **Confirm fit**. Fit rescales any existing X/Y/Z envelopes on that instance.
- **Fit to scene:** Frames all walls, zones, active source extents, the listener array, and drawn path points / look-at targets with an automatic margin rounded to `0.5 m`. Switching away from the `±200 m` default asks for confirmation first, because changing the range rescales normalized host automation envelopes on that instance.
- **Manual Min / Max & Reset:** Enter custom bounds directly (minimum span `1.0 m` for X/Y and `0.5 m` for Z), or press **Reset (±200 m)** to restore global bounds. If a narrower range excludes active objects, a warning shows how many will be clamped; pressing **Undo** restores both the previous range and the exact pre-clamp coordinates in one step.
- **Viewport frame & persistence:** While **Automation range** is open in Edit room, **Plan**, **Front**, and **Side** views draw a dotted box showing the active bounds. Changing range without clamping any object keeps the audio engine output identical and does not invalidate **Bake path**. Non-default ranges are saved in DAW project states and `.verbroom` presets, unioned with local sources/paths under **Keep I/O**, scaled along with the room by **Scale room**, and reset to `±200 m` when loading plain `.txt` or built-in starter rooms.

<a name="outdoor-spaces"></a>

### Outdoor and forest spaces

Because clutter objects are scattered inside the room perimeter, outdoor spaces should start from an open-sky perimeter rather than an empty box:

- **Open sky & treeline perimeter:** Enable **Open sky (no ceiling)** (`ceiling open`) and enclose the clearing with a wide, irregular polygon using high-absorption treeline wall materials (such as `Forest_treeline`) so grazing energy decays naturally without parallel-wall flutter. Keep **Length** moderate (`1.5–2.0 s`) so outdoor air and foliage attenuation dominate.
- **Ground, trunks, and canopy plates:** Choose outdoor ground materials such as `Forest_meadow`, `Soil`, or `Grass` (using floor zones for paths or clearings). Under **Scene → Clutter**, pick **Tree bark** (`Tree_bark`), raise **Min height** / **Max height** up to `12–22 m`, set **Count** up to `36–100`, and keep **Source clearance** high enough (`3.5–4.5 m`) that trunks surround the listening zone cleanly. Add up to a few high semi-transparent **raised plates** with leafy `Forest_canopy` material for realistic overhead crown scatter and rustle without sealing the sky.
- **Built-in forest examples:** Load **Forest (open clearing)** or **Forest (dense canopy)** from the built-in room menu to compare an open woodland glade with sparse canopy plates against a denser timber stand, or use either scene as a starting template.

### FX portal (Preview)

In **Edit room → Scene → Portals**, choose **Add FX portal**. A scene can have up to **8** portals inside or outside the room perimeter. A portal's aperture is a horizontal line segment of length **Width** (`0.5–40 m`) at height **Z** (`0–30 m`), rotated by **Facing** (`−180…+180°`). It has no vertical extent. **X/Y** span `−200…+200 m` and **Level** spans `−36…+12 dB`.

**Z** changes the 3D travel distances, physical delay, air absorption and direction of arrival. The Facing gain on each leg has a floor of `0.15` (about `−16 dB` per factor), so sound can still reach the back of a portal at a lower level. Room walls do not occlude the aperture. Use it to model a distant cliff or facade with Echo, or to add a swept arrival to a short transient with Dispersion. The built-in Forest presets include ready-made Echo portals (two in the open clearing, one in the dense canopy).

The portal has its own **Enabled** switch. Drag it horizontally in **Plan** and **3D**, or change its height in **Front** and **Side**. Each drag gives one Undo step. Press **Esc** to cancel a drag or **Delete** / **Backspace** to remove the selected portal. The Classic **Portal** row shows the module order with a label such as **FX E→D**. The return follows the active output layout per stem bus (`Out 1–4`) and is included in **Export IR**.

| Module | Controls and behaviour |
| --- | --- |
| **Echo** (on by default) | Choose **Distance** for the source-to-portal-to-listener travel time plus optional **Extra delay** (`0–1500 ms`), or **Time** for fixed **Delay** (`0–1500 ms`). Shape repeats with **Feedback** (`0–85%`), **Taps** (`1–8`), **Diffusion**, **Damping**, **Spread** and **Wind mod** (`0–100%`). With Echo off, geometry contributes one physical-time arrival through the centre of the aperture. Extra/fixed delay, repeats, taps, Diffusion, Damping and Wind are bypassed. |
| **Dispersion** (off by default) | Up to 128 all-pass sections give unity magnitude and spread the arrival in time by frequency. **Length** is the requested spread (`0–100 ms`), **Frequency** is the band centre (`100–8000 Hz`), **Width** is `0.5–6 octaves` and **Direction** is **Down** or **Up**. The panel shows the attained length when the section budget reduces it substantially. Dispersion can process the single geometry arrival with Echo off. |

Each module has its own **Enabled** switch and **▲/▼** buttons to change the order. With both modules enabled, **Build-up** puts Dispersion in the Echo feedback loop so successive repeats accrue more dispersion. With Build-up off, a repeat gets a single pass through Dispersion. The two modules are linear in normal operation, so order alone generally sounds the same with Build-up off. During playback, changes to a long sweep can take up to about `0.3 s` to become audible while the engine warms up the new settings.

<a name="scene-states"></a>

### Scene States (Preview)

**Scene States (Preview)** lets a room switch or transition smoothly between up to **3** material states along one automatable control (**Scene State 1**, `st1`, `0…1`) without waiting for a full room rebuild during playback. Every state keeps the same room geometry and changes only surface materials (absorption α, transmission τ, and scattering). Built-in demo preset **Studio door (Scene States, Preview)** is included in the room library: a treated control room and adjacent live room connected by a `Studio Door` segment (`Closed` wooden door ↔ `Open` **Open aperture**, 50 ms transition) ready to audition or automate via **Scene State 1** right out of the box.

Use Scene States when the acoustics of a space change during a cue or mix:
- **Opening or closing a doorway** between a live room and a control room or hallway (switching a door segment between wood and **Open aperture**).
- **Drawing or opening acoustic curtains** along walls to change reverberation time smoothly across octave bands.
- **Flipping an acoustic panel or gobo** between a reflective face and an absorptive face.
- **Coupling two halls through a corridor** (up to 4 engine points) so opening the doors brings in the longer decay of the adjoining space. In **Motion** this works through key switching for a listener who stays in place (see example 3).

#### Creating states and keys

1. Open **Edit room → Scene → Scene States (Preview)** (below **Portals**). In an empty scene the panel shows **No states**.
2. Click **Add states**. Verb Room creates **Scene State 1** with two ready keys so the scene can be saved and reloaded immediately: **Key 0 · Base** fixed at position `0`, and **State 2** at position `1`. If the scene already has a baked late-tail table, a confirmation prompt warns that adding states will pause Bake.
3. Edit **State control name** (`Enter` confirms, `Esc` cancels), pick **Interp** (**Linear** or **Smooth** smoothstep between neighbouring keys), and set **Min transition** (`0–2000 ms`, default `50 ms`).
4. To add a third key, open **+ Add key**, choose a position `k` in `(0, 1]`, enter a name (1–64 characters), and pick **from: Base** (starts with no overrides) or **from: Current** (copies the overrides of the key nearest to the current effective state).
5. To rename or reposition a non-base key later, edit its name or `k` (`0.01…1.00`) directly inside the key card (`Enter` confirms, `Esc` cancels). Moving a key re-sorts the keys by position while keeping its overrides intact. **Key 0** always stays at `0` and uses the base room materials.
6. To delete a non-base key when 3 keys exist, click **×** on its card (at least 2 keys are required). To remove Scene States completely, click **Remove states** and confirm. Every structural edit (state control, keys, overrides) is a single **Undo / Redo** step.

#### Key edit mode and material overrides

Click a non-base key in the list to enter **Key edit mode**. A coloured chip **Editing: \<key\> ×** appears in the **Edit room** toolbar. Click the chip, press **Esc**, select **Key 0**, or leave **Edit room** to exit.

While Key edit mode is active:
- Selecting a surface (or a linked surface group) and picking a material in **Selected → Material** writes a **material override** for that key without altering the base room.
- The Material inspector displays a fixed-height banner **`Base: <base material> → <key>: <override>`**, the target (**Group** or **Material**), and a **`×`** button to clear the override.
- **Target priority (Group vs Material):** **Group** targets all surfaces with the exact same group name (exact match) so they change together; **Material** targets all surfaces sharing that base material. When both exist in the same key, **Group** overrides always take precedence over **Material** overrides.
- **Split openings into their own segment:** Always draw a door, window, or movable curtain section as its own wall segment (and link multi-segment openings into one group) instead of placing a door overlapping an uncut solid wall. An uncut wall behind a door still blocks sound even when the door switches to **Open aperture**.
- **Built-in 0.7 materials:** The material picker includes **Open aperture** (`Open`, α = 0, τ = 1, fully transparent opening), **Heavy wall curtain (opaque)** (`Curtain_heavy_wall`, τ = 0), and **Light wall curtain (opaque)** (`Curtain_light_wall`, τ = 0). Use opaque wall curtains when the fabric hangs over a solid exterior wall so sound does not leak outside the room.
- **Viewport cues (3D and Plan):** Overridden surfaces show a dashed outline in the key's colour and a compact surface badge (`<Group or Material> · <state>`). As `x` moves between keys, their fill, opacity, and hatching interpolate live: doorways switching to **Open aperture** visually open into a transparent dashed frame (visible in both 3D and Plan above lintels), while opaque overrides such as curtains shift tone and hatching continuously. Badges and tint can be hidden in the **Objects** menu (**Scene State labels**, **State tint**; see [Preview visibility](#preview-visibility)); this only changes the display.

#### Main window slider, Audition, Min transition, and automation

- **Main window slider & Edit room Audition:** A compact **Scene State 1** slider bar sits directly beneath the viewport on the **Main** screen (in a fixed-height reserved slot so the layout never shifts when states are added or removed) and stays bidirectionally synchronized with the **Audition** slider in **Edit room → Scene** and host automation (`st1`). Both show key names and coloured position ticks (click a key name to jump straight to it, drag the track, type a number, or use arrow keys). Moving either slider writes **Scene State 1** (`st1`) using a standard host gesture without adding Undo steps or rebuilding geometry, and displays **`eff`** whenever the effective smoothed value differs from the raw host parameter.
- **Live indicator:** The key card currently carrying the dominant weight in the engine is highlighted with a **`Live`** badge.
- **Min transition (`0–2000 ms`, default `50 ms`):** Applies a linear slew limiter to the effective state value so stepped host automation or sudden switches transition cleanly without clicks.
- **Host automation and Creative modulation:** **Scene State 1** (`st1`, index `299`) is a physical room control and works in both **Physical** and **Creative** modes. In **Creative** mode, you can also drive it from the **Modulation** tab using the global target **Scene state Δ** (`sceneState`, range `−1…+1`), which sums with host `st1` and clamps to `[0, 1]` (returning smoothly to `0` contribution when you switch to **Physical**).

#### Engine playback, status, and 256 MB memory budget

In the background, the engine builds each non-base key using the same ray-tracing seed as Key 0. Once adjacent keys are ready, moving **Scene State 1** smoothly blends both the late tail (with correlation-compensated weights ρ) and the direct sound, early reflections, and edge diffraction between neighbouring keys, preserving shared physical path delays while opening or closing apertures and surfaces. In **Motion**, a separate tail snapshot is prepared for every key (supported topologies are listed under Preview limits). When the state stays steady at an intermediate position for at least **100 ms**, the worker collapses the two tail spectra into a single slot (provided memory headroom remains in the budget), returning late-tail CPU load to 1× without an audible seam. During initial preparation or a room/quality rebuild, playback falls back to the nearest ready key or Key 0 until the new bank is ready.

The Scene States status slot has a fixed height so status transitions never shift controls. It shows the current phase, resident bank memory (`extraMemoryMB / 256 MB`, highlighted from 85% onward), and a concise status line (hover for full details). The **256 MB** budget is shared across key tail spectra, the collapsed tail slot, and auxiliary early-reflection worlds. If a scene exceeds 256 MB (for example, long tails with third-order AmbiX at 96 kHz), keys that do not fit are skipped before allocation: the panel shows **Unavailable** with `state-memory-budget`, the tail keeps using any ready keys that fit (falling back to the nearest ready key), and direct/early reflections fall back to Key 0 materials (freeing early-world memory allows tail allocation or collapse to retry).

| Status / badge | Meaning |
| --- | --- |
| **Ready** | All key states are built and resident within the 256 MB memory budget. |
| **Preparing (`r/n`)** | Key states are building in the background; playback uses the nearest ready key. |
| **Building graph (`N/M`)** (`motion-graph-building`) | The key states are ready, and the **Motion** pose graph for several openings is being built in the background (`N` of `M` listener poses). Until it is ready, **Motion** does not follow movement through the openings. See [Motion through two openings](#motion-openings). |
| **Updating** | Updating state tails after a room, quality, or state edit. |
| **Unavailable** | One or more keys could not be built (e.g. 256 MB memory budget exceeded); hover the status line for details. |
| **Ready · short tail** (`motion-ambix-short-tail`, `motion-ambix-first-order-short-tail`, `motion-stereo-short-tail`) | Keys are ready, but the **Motion** snapshot tail is shorter than the full tail. AmbiX1 — up to 2 anchors and a shortened length; AmbiX2/3 — up to 2 anchors and a first-order tail (direct sound and early reflections keep the selected order); Stereo — snapshot tail capped at 2 s at 44.1/48 kHz. |
| **Unavailable · `motion-door-topology-graph-limit`** | The scene has several controlled openings, but they do not fit the walking **Motion** graph: more than 3 openings, more than 8 listener poses (each room counts 1, an inner door 2, an opening to the outside 3), rooms joined in a loop, or a room outside the ceiling plan. One anchor is available: material keys still switch and a listener who stays in place hears the same as in **Physics**, but movement between rooms is not followed. Use **Physics** if the listener walks, or simplify the plan (draw touching segments of one opening as one group; give a door that never opens a fixed material without a state). |
| **Unavailable · `motion-door-topology-single-anchor`** | Spatial **Motion** does not support these openings at all (for example, several openings without a global ceiling, with floor or ceiling plates, or in two sets of rooms that no opening connects). One anchor is available, as above. |
| **Unavailable · `motion-door-missing-room-roof`** / **`motion-door-unsealed-room`** | A house scene has no solid roof (with an open global ceiling), or the roof and walls do not form a supported sealed contour. |
| **Unavailable · `motion-scene-states-cpu-limit-use-512-sample-buffer`** | CPU limit: **Motion** plays the base key. Choose a host buffer of 512 samples or more (see below). |
| **States: tail fixed in Motion (Preview)** | The late tail temporarily stays on the base key: **Motion** is still preparing snapshots, or the scene is not supported. Direct sound, early reflections, and diffraction still follow Scene State 1. This does not mean the tail is always fixed: in supported scenes it changes with the keys. |
| **Bake paused: Scene States** | At least one non-base key has a material override; **Bake path** and **Capture DAW pass for Bake** are disabled until overrides are removed (existing baked tables are preserved). |

#### Preview limits

- **Scope:** 1 active state control (**Scene State 1**; **Scene State 2–4** are reserved host parameters for a future release), up to **3 keys** (including Key 0), and up to **32 material overrides** per key. Only surface materials (α, τ, scattering) change between keys; wall geometry, ceiling height, and FX portals do not animate.
- **Bake interaction:** Whenever any non-base key defines a material override, **Bake path** and **Capture DAW pass for Bake** are paused (**Bake paused: Scene States**). An existing baked table is not deleted and becomes active again if you remove the overrides and the room and path still match.
- **Motion interaction:** in **Motion**, the engine prepares a late-tail “snapshot” for every key in the background and mixes the snapshots by **Scene State 1**; the tail is no longer fixed on Key 0. Three layouts are supported: (a) a door between two adjacent rooms (a straight shared partition, one controlled door); (b) one sealed room with a roof and a single exit to open space (a “house”; the roof is the global ceiling or a ceiling zone above the room with `ceiling open`; convex contour of up to 16 edges; draw the door as its own wall segment); (c) from 0.8.1, several controlled openings that fit the walking graph (see [Several openings](#motion-openings) below). Segments of one opening that touch (leaves, glass, a transom) count as one opening, so draw a door as **one** opening: one segment or a group of touching segments. With one opening, up to 4 listener anchors per key are prepared (Stereo 44.1/48 kHz), or up to 2 (AmbiX; Stereo 96 kHz). Other layouts (openings that do not fit the walking graph, unsealed contours, more complex room boundaries) show **Unavailable** with a code (`motion-door-topology-graph-limit`, `motion-door-topology-single-anchor`, `motion-door-missing-room-roof`, `motion-door-unsealed-room`, `state-memory-budget`, `state-build-failed`). **Physics** remains the accuracy reference. For opening doors we recommend **Motion**: **Physics** has a known limit — the tail when the state changes. On the tested scenes (Stereo, 48 kHz) Motion deviated from Physics by: Direct+Early ≲ 1.2 dB (house), tail ≲ 3.6 dB (house) and ≲ 2.4 dB (street with an open ceiling). These are measurements, not a guarantee for an arbitrary scene. The snapshot bank on these scenes used ≈ 46–58 MiB of the 256 MiB budget (Stereo 44.1/48 kHz).
- <a name="motion-openings"></a>**Several openings (0.8.1):** **Motion** follows a listener who walks through **two controlled openings** (openings whose material a Scene State key changes): a corridor with two doors, a chain of three rooms, a house with two doors to the outside, or a door and an exterior window. Several openings between the same two spaces (two rooms, or a room and the outside) count as one connection. The hard limits are 3 openings and 8 listener poses (one per room, two at each inner opening, three at each opening to the outside). So two openings of a connected set of rooms fit, while three fit only when all of them are between the same two rooms. The rooms must not form a ring, and the scene needs a solid global ceiling without floor or ceiling plates; an opening to the outside follows the rules of the single exit above. The engine prepares one tail snapshot per pose and key, and on the way through an opening the listener hears a mix of the two nearest poses.
- **Building the pose graph:** the graph is built in the background after the key snapshots, and again after every project or preset load (it is not saved). While it is being built, Scene States shows **Building graph (N/M)** and the status line shows **Motion: building graph (N/M)…**; the tail stays the snapshot from the authored listener position. On an i7-14700KF (Windows) it took from about 5 s for a small house (8,000 rays) to about 21 s for two halls with a corridor (48,000 rays; about 33 s with the process in the background). A busy computer can need several minutes. The plug-in does not wait for the graph during an offline render, so start the render after the status shows **Ready**.
- **Pose graph memory and profiles:** on our test scenes the states with their pose graph took about 30–158 MB of the 256 MB budget. If a graph does not fit, Verb Room shortens the shared Stereo snapshot to 2 s, then keeps only the room poses; if it is still too large, **Motion** keeps one anchor. With AmbiX or at 88.2/96 kHz, in scenes with more than 4 engine points or with an opening to the outside, the graph also keeps only the room poses (and the pose just outside each exit).
- **Pose graph accuracy:** on the tested scenes (Stereo, 48 kHz) the late tail stayed within 3.7 dB of **Physics** in the listener's own room, in the neighbouring rooms and near the second opening. With one anchor, as in 0.8.0, the same scenes were off by up to 38 dB in the other rooms (44 dB outside the house). Known deviation: outside a house with the doors closed, the tail of a source inside can be up to about 15 dB louder than in **Physics**, where that tail is very quiet. These are measurements, not a guarantee for an arbitrary scene, and the AmbiX and 88.2/96 kHz graph was not measured this way.
- **Editing while walking:** an edit (material, key, geometry, quality) is heard at once: the tail goes back to the snapshot from the authored listener position with the edit applied. The pose graph is then rebuilt in the background, and until it is ready movement between rooms is not followed. If the listener is far from the authored position at that moment, the tail level can jump noticeably (up to about 14 dB in our tests).
- **Motion tail in AmbiX and Stereo:** AmbiX2/3 have a short first-order tail and up to 2 anchors, AmbiX1 up to 2 anchors; Stereo caps the snapshot tail at 2 s at 44.1/48 kHz (`motion-stereo-short-tail`). A shortened tail can shorten the audible decay. While a scene is being replaced, the spatial mix temporarily keeps one anchor per generation, so the tail level near the door may change briefly.
- **Source movement:** in the shared Stereo tail, source-position automation updates only the gains for the prepared keys and anchors; the tail snapshot is not rebuilt.
- **Listener rotation:** the engine has listener yaw only. External pitch/roll (for example from ambisonic rotation plug-ins) is not reproduced.
- **Freeze and diagnostics:** **Freeze** RT60, room diagnostics, and auto-energy measurements always use **Key 0** (base scene).
- **High-rate / wide-channel CPU:** At **96 kHz / 128-sample** blocks with many points and wide multichannel output (such as 64 points with third-order AmbiX, or long multichannel tails), active movement between keys runs two tail convolutions in parallel and approaches the real-time block budget (measured p99 ~80–92% of the 1.33 ms block during motion on Windows for the accepted 64-point AmbiX3 profile vs ~60–71% static; long multichannel scenes can exceed a 128-sample block while blending; pausing motion for ≥100 ms collapses back to 1× load). This trade-off is accepted for 0.7.0; use a larger host buffer, Stereo/lower order, or keep transitions brief at 96 kHz (NUPC and a hybrid tail are planned for a later version).
- **Motion CPU limit and buffer tip:** at **88.2 kHz and above**, small buffers can trigger **Unavailable** with the code `motion-scene-states-cpu-limit-use-512-sample-buffer` — **Motion** then plays the base key (in the measured profiles this is AmbiX1 up to 128 samples and Stereo/AmbiX2/3 below 512). Choose a host buffer of **512 samples or more**: the status clears and doors change the tail again.
- **Classic UI:** The classic editor does not provide Scene States authoring controls; existing Scene States and host automation of **Scene State 1** still run through the processor.

#### Compatibility and saving

- **Base Key 0 and older builds:** Scene States are stored as `#@verbroom-editor-v2` records (`stateAxis`, `stateKey`, `stateSet`) inside `.txt` scenes and `.verbroom` format 2 presets, and host parameter values `st1–st4` are stored in `<SceneStateValues>`. Older Verb Room builds (0.6.x) ignore these records on load and play **Key 0** without errors—so always author Key 0 as your reference state (for example, closed doors). Re-saving a scene or `.verbroom` from an older version drops Scene States and `sceneState` modulation routes.
- **Keep I/O:** Scene States, `st1–st4` values, and `sceneState` modulation routes belong to the room and are imported with the preset even when **Keep I/O** is enabled.
- **Host Bypass index:** Adding `Scene State 1–4` moved the positional VST3 index of **Bypass** from `299` to `303` (304 total host parameters; VST3 ParamID is unchanged). See [REAPER automation](#controls) for details on older 0.6.x projects with Bypass automation.

#### Scene States examples

1. **Studio door (S1 · 2 keys).** Load the built-in **Studio door (Scene States, Preview)** preset—or build a treated control room and an adjacent live room separated by a solid partition, with the doorway cut out as a separate wall segment (`Studio Door`, linked to group `Studio_Door`) beneath a lintel wall. Assign `Wooden_door` as the base material (Key 0: **Closed**). Click **Add states**, enter Key edit mode on **Open** (`k = 1`), select `Studio Door`, and pick **Open aperture** (`Open`). Automate **Scene State 1** from `0` to `1` over 0.3–3 s (or drag the Main-window slider) to watch the doorway open in the preview and hear direct sound, reflections, edge diffraction, and the live room's tail enter through the opening.
2. **Hall curtain (S2 · 3 keys).** In a single hall, split the side and rear wall segments covered by retractable drapery into a group (`Wall_Curtain`). Assign **Heavy wall curtain (opaque)** (`Curtain_heavy_wall`, τ = 0) as Key 0 (**Closed**). Add a middle key **Half** at `k = 0.5` with **Light wall curtain (opaque)** (`Curtain_light_wall`, τ = 0), and set Key 2 **Open** at `k = 1` to `Plaster`. Using three keys keeps intermediate decay times natural rather than blending only a very dry and a very reverberant tail directly; using opaque wall curtains prevents acoustic leakage through the exterior shell.
3. **Two halls and a corridor (S4 · 2 keys, ≤4 engine points).** Connect a dry Hall A and a reverberant Hall B through a short corridor with two doorway segments grouped as `Corridor_Doors`. Keep the total count at **≤4 engine points** (for example, one mono source in Hall B and a stereo listener in Hall A) so each source keeps its own per-source tail shape. Assign a closed door material on Key 0 and **Open aperture** on Key 1. Opening the doors introduces a clear double-slope decay in Hall A as energy from Hall B couples through the corridor. The corridor has two separate doorways under one global ceiling, so **Motion** builds a pose graph (0.8.1). Once the status shows **Ready**, a listener who walks from Hall A through the corridor into Hall B hears the decay of the space they are in; until then the tail stays the snapshot from the authored listener position.

#### Status codes and `reasonCode` reference

If a state bank cannot finish or an edit is rejected, the UI or host log reports a machine-readable `reasonCode`:

| Engine / UI `reasonCode` | Meaning and action |
| --- | --- |
| `state-rebuilding` | The state bank is rebuilding after a room, quality, or state edit. Wait for **Ready**. |
| `state-memory-budget` | Resident state data exceeded the **256 MB** budget. Shorten tail length, reduce key count (2 instead of 3), or use fewer output channels / lower sample rate; ready tail keys still play while early reflections fall back to Key 0. |
| `state-build-failed` | One or more key states failed to build. Check room geometry, closed boundaries, and material values, then edit or reload the room. |
| `state-motion-fixed` | The late tail temporarily stays on the base key (**Motion** is preparing snapshots or the scene is not supported), while direct sound, early reflections, and diffraction follow Scene State 1. |
| `motion-graph-building` | The **Motion** pose graph is being built (**Building graph (N/M)**). Wait for **Ready**. |
| `motion-door-topology-graph-limit` | Several controlled openings that do not fit the walking graph (more than 3 openings or 8 poses, a loop of rooms, a room outside the ceiling plan). The material keys still switch; the tail stays the snapshot from the authored listener position. Simplify the openings or use **Physics** for a walking listener. |
| `motion-door-topology-single-anchor` / `motion-door-missing-room-roof` / `motion-door-unsealed-room` | The topology is not supported by spatial **Motion**: one door between two rooms, one exit from a sealed room with a roof to the outside, or several openings within the walking graph. Check that each door is drawn as one opening (its own segment or a group of touching segments), the roof is solid, and the contour is sealed. The material keys still switch and the tail stays the snapshot from the authored listener position: a listener who stays in place hears the same as in **Physics**, but movement between rooms is not followed. |
| `motion-scene-states-cpu-limit-use-512-sample-buffer` | CPU limit at ≥ 88.2 kHz with a small buffer. Choose a host buffer of 512 samples or more. |
| `motion-ambix-short-tail` / `motion-ambix-first-order-short-tail` / `motion-stereo-short-tail` | Informational (**Ready**) statuses: the snapshot tail is shortened (AmbiX1; first-order tail in AmbiX2/3; Stereo tail up to 2 s). |
| `state-no-axis` | No scene states are defined in the current room. |
| `contract-minor-required` | An older WebView client (< contract 1.6) tried to call Scene States commands. Update or reload the editor. |
| `feature-unavailable` | Scene States (Preview) are disabled or unavailable in the current host/editor session. |

| Edit / parser `reasonCode` | Meaning |
| --- | --- |
| `state-axis-limit` | At most **1** state control is allowed in Preview (or control ID outside `1`). |
| `state-key-limit` | At most **3** keys (including Base Key 0) are allowed. |
| `state-override-limit` | At most **32** material overrides are allowed on a single key. |
| `state-base-key-immutable` | Base Key 0 cannot be deleted. |
| `state-base-key-readonly` | Base Key 0 cannot be renamed or moved from position `0`. |
| `state-base-key-override` | Base Key 0 always uses the base room materials and cannot hold overrides. |
| `state-too-few-keys` | Scene States must keep at least **2** keys; use **Remove states** to clear them. |
| `state-key-pos-out-of-range` | Key position `k` must lie in `[0, 1]` (and `(0, 1]` for non-base keys). |
| `state-key-pos-duplicate` | Another key already occupies this position (within `1e-6`). |
| `state-unknown-group` | The target surface group name is empty or does not exist in the room. |
| `state-unknown-material` | The referenced base or replacement material does not exist in the room or catalog. |
| `state-invalid-interp` | Interpolation mode must be `linear` or `smooth`. |
| `state-minms-out-of-range` | **Min transition** (`minMs`) must be within `0…2000 ms`. |
| `state-invalid-name` | State control or key name must contain 1–64 non-empty characters. |
| `state-axis-duplicate` / `state-axis-not-found` / `state-key-duplicate` / `state-key-not-found` / `state-missing-base-key` / `state-base-key-pos-invalid` / `state-override-duplicate` / `state-invalid-syntax` | Text-scene (`.txt` / `.verbroom` v2) parser errors: duplicate or missing state control/key/base key, non-zero position on Key 0, duplicate override target on the same key, or malformed `#@verbroom-editor-v2` syntax. |

<a name="sources"></a>

## 5. Sources, the listener, and outputs

![Sources panel with Format, In, Ch, M, S, and per-source and bulk Sum controls](images/manual/sources-rack.png)

*Browser-harness capture with test routing. The first stereo source has Sum enabled, and the second does not.*

| Source control | What it does |
| --- | --- |
| **Outputs** | Shows or hides the **OUT 1–4** bus section in either Sources view. WebView remembers the choice. |
| **Rows \| Strips** | Switches the **Sources** mixer between horizontal rows and vertical channel strips (remembered in user preferences). |
| **Dry** | Segmented **Positioned / Fold down / Pass-through** selector, synchronized with **Mix → Output**. |
| **Format** | Input format for that source, including Mono, Stereo, LCR, Quad, 5.0, 5.1, 7.1, and Ring. |
| **In** / **Ch** | First input and number of input channels consumed across `Sources`–`Sources 32`. Stereo at **In** 3 uses channels 3 and 4 (`Sources 2`). |
| **Gain dB**, **L/R Meter**, **M**, **S** | `−60…+12 dB` fader (double-click resets to `0 dB`, Shift gives fine drag), wide L/R peak meter with **Peak / Smooth** header toggle, peak-hold readout, **CLIP** reset, Mute, and Solo. |
| **OUT 1–4** | Colour-coded output stem bus selector (`OUT 1`–`OUT 4`, shows `OUT N · off → OUT 1` when disabled in the host). Shift/Ctrl-click source numbers for batch assignment in one Undo. |
| **Σ** / **Sum** | Combines a multichannel source into one engine point. It still takes the assigned input channels. For a mono source the switch is unavailable. |
| **All formats…** | Applies a format and renumbers inputs for sources that fit the channel and point budget. The rack reports any sources left unchanged. |
| **Sum for all sources** | Toggles Sum for multichannel sources. The button shows **Sum: all on**, **Sum: all off**, or **Sum: mixed**. Each bulk edit is one Undo. |
| **Keep I/O** | Keeps the local source configuration and output settings when loading a room. Pose and mix settings can still import by source index. |

The rack shows source, input, and point budgets, warns about overlapping or inactive host routes, and displays the **OUT 1–4** bus strips with active status (`on · N ch` or `off in host`) and L/R peak meters. Verb Room supports up to 32 sources, 64 engine points, 64 inputs across up to 32 input buses (`Sources`–`Sources 32`), and 16 rendered outputs per bus (up to 64 total output channels across `Out 1–4`). In REAPER, set `Plug-in bus size = 2` when feeding stereo pairs into `Sources`, `Sources 2`, etc. Check the budgets after changing a format, a point layout, or a send, and hover any control for a short explanation tooltip.

<a name="signal-routing"></a>

### Signal routing at a glance

| Stage | How Verb Room routes and meters it |
| --- | --- |
| **Input buses → engine** | Host sends enter up to 32 input buses (`Sources`–`Sources 32`, 64-channel budget). Each source's **Format** and **In** map channels to engine points (or one point with **Σ** / **Sum**) → modeled room (direct sound, early reflections, late tail, and any active Portals). |
| **Dry** modes | Synchronized in **Sources** and **Mix → Output**: **Fold down** (default on new instances) mixes each source's dry signal into the active layout; **Positioned** uses the acoustic model's direct sound with no raw dry bypass; **Pass-through** (default for pre-0.5.0 projects/presets) passes raw input channel *k* to output channel *k* within the bus width. |
| **Output buses (`Out 1–4`)** | Set **OUT 1–4** per source (Shift/Ctrl-click source numbers for batch assignment in one Undo). `Out 2–4` start disabled in the host; sources assigned to a disabled bus fall back to `Out 1` (`OUT N · off → OUT 1`). |
| **Bus meters** | **OUT 1–4** strips in **Sources** (toggled by **Outputs**) show host bus state (`on · N ch`, or `off in host` with dashed amber framing) and peak meters with peak-hold and **CLIP** reset (L/R on stereo output). |
| **Export IR** | Use the **▾** menu beside **Export IR** for **Per point (flat)**, **Per point by stem folders (Out 1–4)** (`Out1/`–`Out4/`), or **Per stem mix WAV (Out 1–4)** (linear `<base>_OutN.wav` sum including **Dry Fold down**), plus **All stems** or **Out 1 only** through **Out 4 only** filtering (`# Stem Out N` in `_room.txt`). |

### Source profiles (Instrument)

In the source inspector, **Instrument** selects either **None (analytic)** — with a continuous **Directivity** slider (`0` omni · `0.5` cardioid · `1` figure-8, direction set with source azimuth / right-drag) — or a 3D spherical-harmonic directivity profile:

- **Built-in measured profiles (`CC BY 4.0`):** *Human Speech Directivity — Sentence Average* (`th_koeln_voice_sentence`, TH Köln, 13 subjects), *Human Speech Directivity — 8 Phonemes Average* (`th_koeln_voice_phonemes`, TH Köln, 13 subjects × 8 phonemes), and *Studio Monitor — Genelec 8030C* (`genelec_8030c`, Jade Hochschule Oldenburg).
- **Built-in model profiles** use a physical model of acoustic radiation. Choose **Voice — mouth on a sphere (model)**, **Brass — trumpet bell, r = 6.2 cm (model)**, **Brass — trombone bell, r = 10.8 cm (model)**, **Brass — horn bell, r = 15.0 cm (model)**, or **Brass — tuba bell, r = 20.0 cm (model)**.
- **Custom measurements (`.verbdir`):** prepare a `.verbdir` file with `verbdir_tool` (from CSV, HDF5 SOFA, or WAV directories), then choose **Load .verbdir file…** in **Instrument**. The file dialog opens in the last folder you used, or in the Profiles folder the first time. A loaded profile is embedded in the project state. See the [converter guide](#directivity-converter) and [directivity attributions](../THIRD_PARTY_DIRECTIVITY.md).

With a profile selected, **Profile amount** blends from omnidirectional (`0%`) to the full profile (`100%`). **Aim azimuth**, **Aim elevation**, and **Aim roll** apply an aim offset relative to the source orientation; **Flip front/back** rotates the profile `180°` around the vertical axis, and **Reset** returns the aim offsets to `0°`. Check the horizontal **polar plot** (`125 Hz`, `1 kHz`, `8 kHz`) to see which way the pattern faces. Directivity profiles affect **direct sound** and **early reflections**; the **late tail** tracer treats profiled sources as omnidirectional. The listener and its output microphone array keep their own position and orientation.

<a name="directivity-converter"></a>

### Convert a directivity profile on Windows

1. Open the Windows package's **tools/** folder and run **VerbDir Converter.cmd**. Keep the script beside **verbdir_tool.exe**.
2. Choose a **.csv** file for direct conversion. For HDF5 **.sofa**, install Python 3 and press **Set up SOFA support** to check and install **numpy** and **h5py** for your user account. If Python is missing, install it with its PATH option, then reopen the converter.
3. Select a file or folder, check the profile name, press **Convert**, and load the resulting **.verbdir** with **Instrument → Load .verbdir file…**. See Quick start in **tools/VerbDirConverter.md** for details.

### Convert a directivity profile on macOS and Linux

The macOS Universal and Linux x86_64 packages include **verbdir_tool** and the terminal wrapper **verbdir-converter.sh** in **tools/**. Open a terminal in the extracted **tools/** folder and run `./verbdir-converter.sh my.csv`. The wrapper derives the profile name and ID from the file name, writes the **.verbdir** beside the input and validates it. CSV and directional WAV directories need no Python. For HDF5 **.sofa**, run `./verbdir-converter.sh --setup-sofa` once. It checks Python 3, **numpy** and **h5py** and asks before installing anything. Set `VERBDIR_PYTHON` to use a different Python environment. Try `examples/example_directivity.csv` first. See **tools/VerbDirConverter.md** and the [AI-assisted conversion guide](Directivity_AI_assisted_en.md).

### Listener and output routing

Select the listener to set its **X**, **Y**, **Z**, and **Yaw**. In **Settings → Output / microphones**, set **Layout** and check **Rendered / host**. Make room for the output channels in REAPER and route the pins to the track. Stereo and orchestral spaced layouts include **Stereo (ORTF)**, **Stereo (XY)**, **Stereo (Spaced AB)** (`2 ch`, **L–R spacing** `0.2–3.0 m`, omni by default; **Radius** only shown with **Human ears**), and **Decca Tree (LRC)** (`3 ch`: `L, R, C = Out 1, 2, 3`, **L–R spacing** `0.5–4.0 m`, **Center forward** `0.0–3.0 m`, **Center trim** `−18…+6 dB` synchronized with **Fold down** `C`, omni by default while keeping 3 capsules under **Human ears**). Other layouts include Mono, LCR, Quad, 5.1, 7.1, 7.1.4, Ring, and AmbiX. For **Decca Tree (LRC)** and **Stereo (Spaced AB)**, **Fit to scene** expands **Automation range** to cover the full microphone footprint.

| Output | Plug-in output channels | REAPER track channels for this output |
| --- | ---: | ---: |
| Mono / stereo / Spaced AB | 1 / 2 | 2 |
| Decca Tree (LRC) / LCR | 3 | 4 or 6 |
| 5.1 / 7.1 / 7.1.4 | 6 / 8 / 12 | 6 / 8 / 12 |
| AmbiX (1st order) | 4 | 4 |
| AmbiX (2nd order) | 9 | 10 |
| AmbiX (3rd order) | 16 | 16 |

Use more track channels if the inputs need them. The Ambisonic layout fixes its microphone array. Match the decoder to **Ambisonics normalization** and give the track enough channels for the selected order.

| Ambisonics normalization | Channel order and gain |
|---|---|
| **SN3D** (default) | AmbiX, in ACN order with unattenuated W. |
| **N3D** | ACN order with each order \(n\) scaled by √(2n + 1). |
| **FuMa** | Legacy Furse–Malham order WXYZ RSTUV KLMNOPQ with MaxN weights and W at 1/√2. Missing components on a short track bus are silent. |

**Ambisonics level** attenuates every Ambisonic channel equally after normalization. Choose **0 dB** (default), **−3 dB** or **−6 dB**. Meter the decoded signal when comparing with stereo. Project state and room presets store both choices, **Keep I/O** preserves the local settings and IR export uses the selected order and gain.

<a name="controls"></a>

## 6. Controls and modes

**Physical** uses the room-derived decay and levels. **Creative** applies the saved overrides, including **Early level**, **Tail level**, **Doppler**, and the three **Decay by band** controls. **Low 125–250 Hz**, **Mid 500–2k Hz**, and **High 4k–8k Hz** shape groups of bands. The **Decay** graph displays seven modeled curves and estimated RT60 values. Extrapolated portions are estimates.

**Absorption** scales the room's absorption in either mode (0.3–3.0). For a time in seconds, set and press **RT60 target**. The assistant adjusts absorption toward the mid-band target (500 Hz–2 kHz). Check the achieved decay in the graph, especially when the requested value is outside what the modeled room can reach.

**Motion (experimental)** sits beside **Physical / Creative** and works with either mode. It prepares a reference late tail and a per-channel energy grid in the background. As sources and the listener move, it updates the direction and decay of the tail in real time without Bake. Existing baked tables are available again when you turn Motion off.

On cold start, direct sound and early reflections play while the late tail prepares (about 0.5–1.6 s in the measured scenes), then the tail fades in over 150 ms. With five or more sources, a soloed source behind a partition can retain the shared decay shape of the room even as its tail direction and level follow the opening. Rapid simultaneous movement of a single source and the listener in a large hall can also reduce accuracy. In the MO5b benchmark with 16 outputs and 128-sample blocks at 48 kHz, the audio thread averaged 365 µs per block with 8 sources and 623 µs with 32 sources (p99 686 and 951 µs respectively). In scenes with [Scene States (Preview)](#scene-states), **Motion** prepares a separate tail snapshot for every key (supported topologies and limits are described in the Scene States section).

**Size** scales the room and poses at runtime and is available in both modes in this build. The **Scale room** action in Edit room changes geometry once. **Predelay**, **Stereo width**, **Duck** (**Amount** and **Release**), and **Freeze** are Creative controls. Predelay delays wet sound, Stereo width adjusts spatial width where available, Duck attenuates the reflected sound while input is present, and Freeze holds the tail. Switching into Physical leaves the saved overrides available for the next switch to Creative.

In **Mix → Output**, the segmented **Dry** control (**Positioned / Fold down / Pass-through**, mirrored synchronously in the **Sources** header) selects how dry sound is rendered. **Positioned** makes the direct sound follow source and listener positions while **Mix** adjusts the amount of reflected sound. **Fold down** mixes each source's dry signal into the active output layout with a 10 ms crossfade, and **Pass-through** keeps the legacy raw input *k* → *k* behavior. Under **Listen · solo**, use **Direct**, **Early**, and **Tail** to audition components, including combinations. **Output** controls the overall output gain, and **Makeup** adds gain (**Auto** sets Makeup from the last completed model, so stop moving first).

**Dry modes: Positioned, Fold down, and Pass-through.** Verb Room outputs on `Out 1` (and enabled `Out 2–4` stem buses up to 64 total output channels). With **Positioned** selected, raw inputs never bypass the room: every source's direct sound is rendered by the acoustic model, and source **Gain**, **Mute**, and **Solo** control it. With **Fold down** selected (the default for new instances), **Mix** equal-power crossfades the modeled room with a per-source dry downmix into the active layout (stereo `L/R` with mono at `−3 dB`, surround `C` / front `L/R`, or AmbiX `W`), respecting source **Gain**, **Mute**, **Solo**, and the source's **OUT 1–4** stem bus; **Listen · solo** keeps output 100 % wet. With **Pass-through** selected (the default when opening pre-0.5.0 projects and presets for bit-identical compatibility), **Mix** crossfades the room with raw input channels passed straight through as channel *k* → output *k* up to the bus width (gated per mapped source by **Mute** / **Solo**, unaffected by source **Gain**). On a 2-channel bus, track channels 3 and above pass untouched through the host outside Verb Room, so monitor only your intended bus channels or disable the dry track's master/parent send.

**Multichannel and Ambisonics outputs.** Verb Room renders up to 16 layout channels `R` per active bus (4 for Quad or 1st-order AmbiX, 6 for 5.1, 12 for 7.1.4, or 16 for 3rd-order AmbiX/Ring) and keeps any extra host channels beyond `R` on a wide single bus silent when **Positioned** or **Fold down** is active. When `Out 2–4` stem buses are enabled, all active output buses share the main layout within the 64-channel output budget (`R × active buses ≤ 64`, so 64-channel 7th-order AmbiX is only available when `Out 2–4` are disabled). With Ambisonics or surround layouts, keep **Positioned** or **Fold down** active (**Pass-through** mixes raw inputs *k* → *k*, which does not match surround speaker beds or Ambisonic components).

### REAPER automation

The FX parameter list exposes **Mode**, **Size**, `absorption`, `decayLow`, `decayMid`, `decayHigh`, **Early Reflections**, **Tail Level**, **Early Diffusion**, **Doppler Strength**, **Predelay**, **Stereo width**, **Freeze**, **Duck amount**, **Duck release**, **Dry/Wet Mix**, **Positioned Dry**, **Solo Direct**, **Solo Early**, **Solo Tail**, **Output Gain**, and **Makeup**. It also exposes numbered source **Gain**, **Mute**, and **Solo**, plus the pose and path parameters described below. The mode determines which parameters affect the sound. The processor exposes 283 APVTS parameters, 16 Mod Out slots (indices 283–298), and 4 Scene State slots (Scene State 1–4, `st1`…`st4`, indices 299–302; 303 processor parameters total). VST3 hosts show 304 parameters with Bypass at index 303 (in total: 283 APVTS + 16 Mod Out + `st1`…`st4` + Bypass; REAPER may display Bypass as parameter 304/305 depending on the host's numbering; the VST3 ParamID is unchanged).

Room drawing, surface materials, source routing and profiles, output layout, tail quality, the **RT60 target** action, **Auto** makeup, and the bake buttons are editor commands. Automate the resulting **Makeup** or `absorption` parameter when you need an envelope for that value. To give DAW X/Y/Z envelopes finer lane resolution inside a specific room, configure **Edit room → Scene → Automation range**.

#### VST3 host parameter layout (as of 0.7.0)

Verb Room exposes **304** VST3 host parameters in a fixed order: `0–282` room, source, listener, mix, and path parameters (APVTS, unchanged from 0.6.x); `283–298` `Mod Out 1–16` (`mo1`…`mo16`, unchanged from 0.6.x); `299–302` `Scene State 1–4` (`st1`…`st4`, linear `0…1`, default `0`; `Scene State 2–4` reserved for future multi-state controls); `303` `Bypass` (`kIsBypass`, VST3 ParamID `0x62797073`).

**0.6.x project compatibility:** All 299 existing working parameters (`0–298`) keep identical indices and IDs, and the Bypass VST3 ParamID is unchanged. In DAWs that store automation lanes by positional parameter index (such as REAPER `.rpp` `PARMENV`), verify any existing **Bypass** envelope in projects saved with 0.6.x and re-assign it from index `299` (`Scene State 1`) to index `303` (`Bypass`) if needed. Older projects and presets initialize `Scene State 1–4` to `0`.

<a name="stems"></a>
### Stems workflow

Verb Room exposes four VST3 output stem buses (`Out 1–4`). `Out 2–4` start disabled so existing 1-in/1-out projects stay compatible. In **Sources**, pick **OUT 1–4** per source (or Shift/Ctrl-select multiple sources to assign them together) and enable the corresponding `Out 2–4` pins in REAPER's Pin Connector (set `Plug-in bus size = 2` for stereo pairs alongside `Sources 2..` input buses, keeping total inputs ≤ 64 and total outputs ≤ 64). Any source routed to a disabled host output falls back automatically to `Out 1` (`OUT N · off → OUT 1`). Shared **Duck**, **Motion-EQ**, and **Freeze** capture ensure that summing active `Out 1–4` buses at unity gain matches the full mix; heavy multichannel layouts (`7.1.4`, `AmbiX3`) with multiple active stems and many sources increase CPU load and trigger a UI warning.

In hosts where auxiliary VST3 effect outputs are unavailable or ignored (such as Cubase insert tracks, Ableton Live, Bitwig, or Logic Pro AU), render stems sequentially instead: pass all host inputs on every pass, solo one group's **Source Solo** buttons per pass from the same transport position, and sum the exports at unity gain. With up to 4 sources or static scenes, sequential passes null with the full mix to float precision; **Freeze** and shared **Motion** tails (5+ sources) can show small pass-to-pass differences (`−27…−46 dB`).

<a name="movement"></a>

## 7. Movement and paths

1. Select one source or the listener. Under **Path**, press **Draw path**. Click at least two points in the viewport and finish with Enter, a double-click, or **Drawing… (Finish)**. Escape cancels the draw. Use **Edit** to drag, insert, append, or remove points. Use **Clear** to remove the path and return to static XYZ.
2. Turn on **Enabled** to follow the path. **Closed** joins the end back to the start. **Smooth** curves through the points. With a closed path, **Laps** sets the number of circuits across the movement window, or turn on **Endless (∞)** to circulate continuously at a constant speed for as long as the transport runs.
3. Drag **Position** to check the movement. **Start %** and **End %** define the window within the 0–100% control range, with the object held at either end outside that window. Point **Time %** keys set when specific points are reached within the window. Easing shapes travel between points. The **Path timeline** button opens the timeline panel, where you can see windows, keys, and playheads together. Its horizontal axis is Position percent. Put the timing in seconds or beats on the REAPER envelope.
4. To couple paths, assign each enabled path to the same **Group** under **Coupling**. Each object keeps its own route, time window, and easing, and the group shares one **Position** driver. Read **Drives Group …** or **Driven by …** in the inspector. A follower's own Path position envelope does not drive the group.
5. Choose **Orientation**. **Manual** follows the source's **Azimuth** or listener's **Yaw**. **Along path** follows path direction, and **Look at** faces a source, the listener, or a fixed **Point…**. In WebView, activating **Along path** or choosing a **Look at** target sets Azimuth/Yaw to zero in the same Undo step, unless you are holding the Azimuth/Yaw knob at that moment (in which case the reset is skipped and only the orientation mode or target changes). Later changes to the angle act as an offset. Loading a project or preset preserves the saved angles. Undo and Redo restore both the orientation mode and the source's Azimuth or listener's Yaw from WebView, the native/Classic editor, or host-key undo commands. **Profile aim** remains an additional adjustment for the source profile.

![Timeline panel with the listener and a source on different windows in Group 1](images/manual/group-timeline.png)

*Browser-harness capture with test paths. Voice (Source 1) drives Group 1, and the listener begins at 25% on the same Position axis.*

### Ready-made closed path shapes & Endless loop

Instead of drawing closed curves by hand, use the **Shape** generator under **Path** to create geometrically exact closed trajectories:

- **8 closed shapes:** **Circle** (true circle within 0.05 % of radius using smooth centripetal spline nodes), **Ellipse**, **Figure-8 (∞)** (lemniscate of Gerono crossing the centre twice per cycle; a newly selected Figure-8 automatically offsets its default centre by at least `1.5 m` from the listener inside the room so the source does not pass through the listener on every lap), **Square**, **Rectangle**, **Triangle**, **Star (5-point)**, and **Spiral** (closed in/out loop with configurable turns and independent **Start Z** / **End Z** heights of the first and last point, rising or falling linearly across the spiral).
- **Live shape parameters & old-shape ghost:** **Path → Shape** groups controls in a responsive grid, with sliders for size, height, rotation and phase. Adjust **Centre X/Y** (with an **On listener** button to centre explicitly on the listener), **Radius / semi-axes / half-sides**, **Height Z** (or **Start Z** and **End Z** for **Spiral**), **Rotation (°)**, **Start phase (°)**, **Direction** (`CCW ↺` / `CW ↻`), **Turns / Loop** (for **Spiral**), and **Nodes** (where applicable). Dragging any parameter readout or typing a valid number updates **both the dashed preview and the active path live** while coalescing the entire drag or typing gesture into **one Undo step** on release/`Enter`/blur (pressing `Esc` during a drag or edit cancels and restores the previous geometry). When you switch to a new shape on an object that already has a path, the previous shape remains visible in Plan and 3D views as a dim dotted **old-shape ghost** until the next shape change, deselect, clicking empty viewport space, or pressing **`Ghost ×`**.
- **Room safety & collapsible XYZ point list:** If the shape extends beyond the room walls, floor/platforms, or ceiling, a live warning appears with a **Fit to room** button that scales the shape uniformly inside the room (the live path is always clamped safely inside the room). Below the path controls, the **Points (N)** XYZ coordinate list is a collapsible section—automatically collapsed by default when a path has more than **8 points** (remembered per session in UI state only) to keep compact windows clean.
- **Endless (∞) circulation, live marker & control lock:** On any **Closed** path, turn on **Endless (∞)** to keep the object circulating at a constant linear speed without a lap count for as long as the DAW transport runs. Set **Period (s)** (`0.25–3600 s` per lap) or **Speed (m/s)** (linked to path length). Circulation starts at the phase defined by **Position** (and any timeline window/time keys) and computes double-precision phase directly from the transport sample position, guaranteeing zero drift over hours and identical offline renders. While **Endless** is active, the viewport displays a live moving position marker with a short fading trail and direction arrow along the trajectory, and the **Position** and **Laps** controls are locked (`Endless: position is driven by transport`, preserving their values and restoring them when **Endless** is switched off). Baked late-tail tables are bypassed while **Endless** is on (use **Motion** mode for continuous moving tails); the classic editor also provides a compact shape selector, radius control, **Apply** button, and **Endless** toggle.

### Link to path (rig)

1. Create four sources named **Body**, **Head**, **Hands**, and **Feet**. Assign each its own input. In **Body → Path → Shape**, create a **Circle** at a height of 1.5 m with enough clearance from walls and other surfaces. Enable the path and turn on **Endless** if the character should keep walking while the transport runs.
2. Select **Head** and choose **Path → Link to path… → Body**. Select **Hands** and **Feet** under **Link several sources**, then apply. All three begin at Body's position.
3. Select each follower and set its **Forward / Left / Up** offsets in metres. Drag a value or double-click to type it. Each gesture is one Undo step. Escape restores the value from before the gesture.

| Source | Forward | Left | Up |
| --- | ---: | ---: | ---: |
| Head | 0.00 | 0.00 | +0.30 |
| Hands | +0.10 | +0.35 | −0.35 |
| Feet | +0.15 | −0.10 | −1.30 |

```text
Plan                                 Elevation
                    ↑ Left              Head •
                    │                        ↑ Up (room Z)
Path ─────────── Body •──→ Forward      Body •
                                         Feet •
```

**Forward** follows the horizontal projection of the travel direction. **Left** turns 90° from it in plan, and **Up** always points along room Z. The frame uses the drawn geometry. It holds the nearest valid direction at an end or on a vertical portion, and stays fixed while the source is stopped. The processor clamps the resulting position to room boundaries.

Each follower uses Body's **Position**, timeline, **Laps**, **Endless**, and **Path LFO**. A follower can still set its own orientation and Azimuth keys. **Follow wander** starts on and shares Body's displacement. Turn it off for a source that should follow the drawn curve without that displacement. Plan and 3D show a pale offset curve, a dashed connection to Body, and the live position under the same visibility rules as other paths.

The target must be a source, or the **Listener**, with an enabled path of at least two points. Chains and cycles are refused. The Listener can never follow a path, and a source that is itself followed cannot be linked. Linking replaces the follower's previous curve and **Coupling** assignment. **Unlink (keep as own path)** samples the offset curve into up to 64 points. Clearing Body's path or removing Body applies that conversion to all followers in one undoable command. The sampled path approximates the original motion and does not retain individual timing keys.

**Following the Listener (first person).** When the Listener has an enabled path, **Listener** appears in the **Link to path…** list. A source linked to it follows the Listener's trajectory with its own **Forward / Left / Up** offset, for example footsteps that walk with the camera. Choose how **Forward** is turned with the **Forward** switch. **Path direction** (the default) follows the Listener's direction of movement. **Listener view** follows where the Listener looks, so the offset turns with Yaw (manual Yaw, Along path, Azimuth keys or Look at). Use it for first-person sound such as footsteps or breathing. You can switch it later in the follower's **Path** panel, one Undo step per change. If the Listener's path is cleared, every follower keeps its motion as its own path in the same Undo step. **Unlink all** is also available through the `path.unlinkAll` command. In **Plan** and **3D** the preview shows `preview approximates listener view` when it cannot reproduce the Listener's Yaw exactly without live playback data.

A source cannot be followed by the Listener. Older plug-in builds (0.7.0 and earlier) cannot read a Listener link: they open the project with that source as a static source, and a newer build restores the link.

Linked followers always use the live tail, including when **Follow wander** is off. Use **Link to path** with **Motion**, which renders moving tails live. If each object needs a baked tail, draw a separate path for each object. **Bake** processes eligible independent paths. The classic editor loads and saves rigs through the same processor.

### Editing in Path timeline

- **Follow DAW** is on by default. The playhead follows the host's **Position**. Turn it off and scrub the ruler, Azimuth strip or path bar to preview the base pose. **+ Key** uses the local playhead. The preview omits live Endless motion, Path LFO and Wander. DAW playback still uses the host Position. Hold **Alt** while dragging the path bar to move the Start/End window when Follow DAW is off.
- **Linked** redistributes automatic points between timing keys. In **Independent**, dragging or using the arrow keys moves the selected marker, with a gap of 0.01 percentage points to adjacent markers. Automatic markers between the nearest keys receive explicit times to keep them in place. A drag is one Undo/Redo step. Both switches are stored as WebView preferences, outside the project and presets.
- Right-click a source name and choose **Clear timing keys (N)** or **Clear azimuth keys (M)**. Timing keys return to Auto. Each action affects that source and takes one Undo step.

### Azimuth keys

Each moving source or listener (`points >= 2`) has an **Azimuth** sub-row under its path bar in **Path timeline** with an angle curve that scales to fit multi-turn keys. Azimuth keys apply only when **Orientation** is set to **Manual** and take priority over direct control of the object's **Azimuth** slider:

- **Add & edit keys:** Press **+ Key** to capture the current angle at the playhead, or double-click empty space on the Azimuth strip. Click a key marker to use **Angle** in the persistent azimuth footer (slider or double-clicked readout; **Shift** gives 0.1° fine steps).
- **Multiple turns:** Set **Angle** to 0° at the start and +720° at the end for two turns. Keys within ±180° use the shortest arc. When any key exceeds that range, every segment interpolates the entered angles and preserves full turns. The range is ±23,040° (64 turns in either direction). Drag beyond the slider edge to add turns. Its bounds grow as the value increases. Loop keys follow Position across the full range, and Endless repeats them on each lap. For a smooth Endless seam, set the first and last angles a whole number of turns apart.
- **Timing, curves & removal:** Drag a key left/right between neighbours (**Shift** = 0.05 % fine snap) or nudge a focused marker with **Left/Right** arrows. Right-click a key for **Linear**, **Ease in**, **Ease out**, **Ease in-out**, **Hold** (stepped orientation), or **Delete key** (**Del** / **Backspace** also deletes). Every drag gesture records a single undo step.
- **Viewport rotation:** Right-dragging in **Plan** or **3D** updates only the selected key or a key within ±0.5 % of the playhead; rotating elsewhere without a selection leaves keys unchanged and shows a viewport hint. Objects with 0 keys still rotate their host **Azimuth** control directly.
- **Locked slider & other orientation modes:** With active keys in **Manual** mode, the inspector's **Azimuth** slider shows the interpolated angle as read-only (`Azimuth keys: N` + **Timeline** focus button). Switching to **Along path** or **Look at** dims the strip and keeps the keys. A legacy Along path offset appears as **Extra offset °** until it is cleared.

![Path timeline showing an Azimuth key curve, Hold step, wrap across 180 degrees and selected-key Angle editor](images/manual/azimuth-keys.png)

*Browser-harness capture of a moving Voice path with four Azimuth keys (Ease in-out, Hold, and ±180° wrap) and Key 2 selected in the Angle editor.*

### Draw or write the envelope in REAPER

Use the FX parameter list to show the envelope for **Source 1 Path position** (or the appropriate source number), or **Listener Path position** for an independent listener. For a Group, show only the driver's envelope. Set two points at the desired start and end times, with parameter values at the bottom and top of the range (0 to 1 in the plug-in parameter, or 0% to 100% on its Position display). Start with a linear ramp. Add flat sections before and after the ramp if you want to hold the endpoints.

To write the movement live, enable **Path** and **Follow DAW**, select **Touch**, **Latch** or **Write** in REAPER, start playback, and drag the object's marker in **Plan**, **Front**, **Side** or **3D**. One drag follows the drawn path and writes one **Path position** gesture for the source or listener. For **Group** or **Link to path**, the gesture goes to the path driver. Hold **Shift** or **Alt** when starting the drag to move the base X/Y position freely. With **Follow DAW** off, the active-path drag sends no automation to the host.

In REAPER, enable automatic addition of envelopes when writing automation so a gesture can add the lane for you. You can also show the appropriate **Path position** envelope before writing.

Static source/listener **X**, **Y**, and **Z**, source **Azimuth**, and listener **Yaw** are also host parameters. An enabled path supplies XYZ from Position. Use static XYZ automation for movement without a drawn path. Path points, timing windows, easing, laps, group assignments, and orientation mode/target are edited in the plug-in. Use **Keep processing during silence** in **Settings** if Position automation must take effect before the first sound. This uses more CPU.

<a name="motion-modulation"></a>

### Motion modulation

In **Creative** mode (`Mode = Creative`), two additional modulation tools let scene motion shape audio dynamically: **Modulation routes** and **Path LFO**. Both are strictly **Creative-only**: switching back to **Physical** bypasses all modulation cleanly while preserving every route, curve, and LFO setting intact for when you return to **Creative**. Clear hints indicate this in the **Modulation** tab and **Path LFO** inspector.

#### Modulation routes (`Modulation` tab & floating editor)

Each route links a **Source object** (`Source 1..32` or **Listener**) and one of 18 spatial/motion **Drivers** to a per-source or global **Target**, shaped by a transfer curve and attack/release smoothing (up to 64 routes per instance):

- **Docked bottom editor & optional detach:** The full **Modulation** editor (toolbar with **+ Add route**, **Add from preset…**, route list on the left, interactive curve, node bar, ranges, and live telemetry on the right) lives right inside the bottom **Modulation** tab; drag the inspector/tabs splitter upward to give it extra room. Click **Detach ↗** (or the **Mod** toggle in the viewport toolbar, available in both **Main** and **Edit room**) to open the optional floating **Modulation editor** over the scene. When detached, the bottom tab displays the compact route list and **Dock ↙**; drag the floating header to move (double-click to reset), resize from the top-right grip, collapse (`−`), or press `Dock ↙` / `Mod` / `×` / `Esc` to dock back. Picking from **Add from preset…** always appends a new route (selecting it, briefly highlighting its row, and confirming `Added route: <Driver → Target>` in the status bar without overwriting the current route), and double-clicking a route selects it directly without popping up extra windows. Each route row clearly lists its full **Driver → Target**, object scope, explicit **Active / Off / Bypassed** status, and live target readout with units.

  ![Docked Modulation tab with a Distance to listener to Low-pass route, transfer curve, and live telemetry](images/manual/modulation-docked.png)

  *Docked **Modulation** tab showing a **Distance to listener → Low-pass** route (`In 1–15 m`, `Out 20000–1400 Hz`), its transfer curve, and live telemetry readout.*

- **Transfer curve, smoothing, and live readout:** Drag 2–8 nodes on the interactive curve graph (double-click empty plot or press **+ Node** to insert; **Del** or **− Node** removes; one drag gesture records a single undo step). Toggle **Smooth** per segment, edit numeric **Node X / Y**, **In / Out** ranges, **Invert**, **Clamp**, **Atk ms** (0–2000 ms), and **Rel ms** (0–5000 ms). The **Live telemetry** panel and moving crosshair below the curve show the real-time driver and output target values.

![Detached Modulation floating panel with two routes, 5-node curve, and live telemetry](images/manual/modulation-panel.png)

*Detached floating Modulation panel showing two active routes, a 5-node curve, and live driver/target telemetry.*

#### Drivers and targets

The 18 drivers provide the values below. **In** lists the default mapping range, which you can edit.

| Driver | Default In |
|---|---|
| Distance to listener | 1–15 m |
| Distance to point (reference **X / Y / Z**) | 0–15 m |
| Distance to nearest wall | 0–5 m |
| Azimuth to listener (relative to listener heading) | −180…+180° |
| Elevation angle | −45…+45° |
| X position, Y position | −10…+10 m |
| Z height (world Z) | 0–5 m |
| Speed (smoothed 3D speed) | 0–10 m/s |
| Radial speed (positive away, negative toward the listener) | −10…+10 m/s |
| Path position (includes Path LFO) | 0–1 |
| In zone, Zone index, Distance to zone ([Trigger zones](#zones)) | 0–1, 0–4, −1…+3 m |
| Height above floor | 0–3 m |
| Angle off-axis | 0–180° |
| Source-to-source distance | 0–15 m |
| Direct occlusion | 0–100% · 1 kHz |

- **Height above floor** measures from the highest floor plate beneath the effective source or listener centre, or from Z = 0 if no plate applies. Raised ceilings are excluded. The distance is in metres before Size scaling.
- **Angle off-axis** measures the 3D angle from the source's horizontal yaw axis to the listener. It is 0° on-axis and 180° behind the source, independent of the instrument profile's **Aim**. Select a source in **Object**.
- **Source-to-source distance** measures the 3D distance between the two source centres before Size scaling. Pick another source under **Reference source**. The route needs a valid reference to run.
- **Direct occlusion** measures energy lost from the direct path at 1 kHz. Select a source in **Object**. The reading typically lags by one or two processing segments and can take longer while the engine updates multiple points. Diffracted sound can remain audible at 100%.

There are 12 audio targets plus **Host output only**. Use **Apply to** for targets that address an individual source.

| Target | Output range | Scope |
|---|---|---|
| Source gain Δ | −60…+12 dB | Individual source |
| Source low-pass, Source high-pass | 20–20,000 Hz | Individual source |
| Source low shelf, Source high shelf | −12…+12 dB | Individual source |
| Early level Δ | −60…+6 dB | Global |
| Tail level Δ | −48…+12 dB | Global |
| Wet / dry mix Δ | −100…+100% | Global |
| Portal level Δ | −48…+48 dB | One portal or **All portals** |
| Out bus level Δ | −60…+12 dB | **Out 1–4** |
| Directivity amount | −100…0 percentage points | Individual source with an instrument profile |
| Scene state Δ | −1…+1 | Global (Scene State 1) |
| Host output only | 0–1 | External modulation |

- **Portal level Δ** scales the portal return. Routes set to **All portals** and routes addressed to the same portal add together. The resulting level, including the portal's base level, is clamped to −36…+12 dB.
- **Out bus level Δ** scales the entire selected output, including wet, dry, LFE, portal return, and the held Freeze signal. Duck and Freeze processing stay at their current settings. With different levels per stem, summing the outputs gives a weighted sum. If a bus is disabled and its audio falls back to Out 1, the Out 1 level applies.
- **Directivity amount** scales the source's original profile Amount. A resulting scale of 0% is omnidirectional, and 100% uses the original Amount. The target affects direct, diffracted and early sound. The tail and portal feed retain the base Amount. The target is available only for instrument profiles. With an unavailable audio target, a valid driver can still feed **Mod Out** and MIDI.
- **Scene state Δ** offsets **Scene State 1** (`stateAxis = 1`). Multiple routes sum in `−1…+1`, add to the host **Scene State 1** parameter, clamp to `[0, 1]`, and pass through **Min transition** slew. Like all routes, it applies only in **Creative** mode (smoothly returning to `0` contribution in **Physical**, while host **Scene State 1** continues to work). Under **Keep I/O**, `sceneState` routes import with the room as room-global routes.
- **Combining and editing routes.** Multiple routes addressing the same target add in dB, percent or percentage points, with LPF and HPF combined in log₂ octaves. Output ranges are clamped to each target's domain. Changing **Target** resets the output range and restores a linear curve in one Undo step. Changing **Driver** resets the input range to its default.

#### Examples and compatibility

- Map **Direct occlusion → Source low-pass** from 0–100% to 20,000–1,400 Hz to darken a source as its direct path becomes obstructed.
- Use **Source-to-source distance → Source gain Δ** to fade a source as it moves away from the selected reference source.
- Use **Height above floor → Tail level Δ** to vary the late field as an object moves above a floor plate.
- Use **Out bus level Δ** to automate a motion-driven stem fade that includes both wet and dry audio.
- Map **In zone** or **Path position → Scene state Δ** to open a doorway as a source approaches the threshold.

Older 0.5.3–0.6.x plug-in builds skip routes with an unknown driver or target (including `sceneState` in 0.6.x). Saving again in an older version drops the skipped route, including its Mod Out and MIDI assignments. **Doppler amount** modulation is deferred.

#### Path LFO

Moving paths (`points >= 2`) include **Path LFO** controls in the source or listener path inspector alongside **Position** and **Coupling**:

- Toggle **Path LFO** and choose **Shape** (`Sine`, `Triangle`, `Saw`, `Square`, `Smooth random`), **Rate** (`0.05–8 Hz`), **Depth** (`0–100 %` of path range), and **Phase** (`0–360°`).
- **Swing & end-of-path safety:** **Path LFO** modulates around the **Position** slider (`Swing a–b %`). When swing crosses `0 %` or `100 %`, a live warning explains boundary behavior (**Closed** paths wrap around `[0, 100%)`, whereas open paths clamp at `0 %` and `100 %`), and a **Keep inside path** button clamps **Depth** cleanly to the largest integer percentage that fits inside `[0 %, 100 %]`. Path LFO follows host transport playback (standing at phase `0°` when stopped, or free-running in offline/standalone renders without transport).
- **Base path & Bake compatibility:** The viewport always displays the **base path geometry** (the Path timeline highlights the oscillation range around the playhead). Enabling or adjusting Path LFO does **not** alter path geometry and leaves an existing **Baked** table valid.

![Path LFO controls in the path inspector beside Position and Coupling](images/manual/path-lfo.png)

*Browser-harness capture in Edit room showing Path LFO controls (Smooth random, rate, depth, phase), live Swing readout, boundary warning, and Keep inside path button.*

#### Path wander

Whereas **Path LFO** shifts an object *along* its drawn trajectory, **Path wander** adds a smooth, deterministic random displacement *across* the path (horizontal perpendicular in plan and vertical along Z) so each lap on a closed loop feels alive and slightly different ("fly around the listener"). Like **Path LFO**, it is **Creative mode only**:

- Toggle **Path wander** beside **Path LFO** in the path inspector and use **Reseed** (`#seed`) to generate a different deterministic trajectory without changing amplitudes or rate.
- Adjust **Horiz amp** (`0–20 m`, slider `0–10 m`) and **Vert amp** (`0–10 m`, slider `0–5 m`) for target RMS transverse displacement, **Rate** (`0.05–8 Hz`, with live correlation time readout `corr s` / fraction of an Endless lap), and **Smoothness** (`0–100 %`, interpolating from C1 Catmull-Rom to C2 cubic B-spline).
- **Pin ends** tapers the displacement smoothly to zero at both ends of open paths (closed paths interpolate continuously across the closure seam with zero jump). **Horiz only** suppresses vertical Z displacement while preserving your **Vert amp** value.
- **Room clamp, orientation, and Bake:** Displaced poses are clamped inside the room walls, floor, and ceiling (never crossing walls). **Along path** keeps facing the undisplaced path tangent (no flipping on transverse wobbles), while **Look at**, **Doppler**, and **Modulation** drivers follow the live displaced pose. In the viewport, a translucent emerald tube displays the wander amplitude envelope along the path. When **Path wander** is active in Creative mode, **Bake path** tables are temporarily bypassed and restored intact when Wander is turned off or switched to Physical (use **Motion** mode for continuous moving late tails).
- **Classic UI:** Provides compact **Wander**, amplitude slider, and **Reseed** controls for the selected path.

#### Using modulation in other plug-ins

Every modulation route in **Creative** mode includes an optional **Host out** slot (`—` or `1`–`16`), corresponding to the sixteen automatable host parameters **`Mod Out 1`** … **`Mod Out 16`** exposed at the end of Verb Room’s parameter list (listed like any normal parameter so DAWs such as REAPER allow linking to them):

- **Target options:** Pick any internal Verb Room target to modulate both Verb Room and a host slot at once, or set **Target** to **Host output only** (`none`) when you want a pure external modulation curve without altering Verb Room’s own sound.
- **Output format & modes:** Each active slot outputs the route’s **smoothed curve in normalized `0–1` range** (before target-range scaling), clamped to `[0, 1]` and updated once per audio block when changed by more than `1e-4` (with up to one block of latency relative to track effects before or after Verb Room). If multiple enabled routes target the same slot, the last enabled route in the list wins. Switching back to **Physical** mode returns all `Mod Out 1–16` parameters smoothly to their neutral **`0.5`** value.
- **Do not draw automation on `Mod Out 1–16`:** Although `Mod Out 1–16` appear in parameter and envelope lists so hosts can link to them, they are **outputs driven only by Verb Room’s modulation matrix**. Writing host automation envelopes or manually moving `Mod Out` controls is **ignored** and has no effect.
- **REAPER setup (`Link from FX parameter`):**
  1. Insert Verb Room in **Creative** mode and add a route (e.g., **Distance to listener → Host output only**, **Host out** = `1`).
  2. Open another FX before or after Verb Room on the track (or route across track FX in REAPER), click the target parameter’s **Param** button → **Parameter modulation / MIDI link**.
  3. Enable **Link from FX parameter**, pick **Verb Room** → **`Mod Out 1`**, and adjust offset/scale as needed.

<a name="zones"></a>

#### Trigger zones

A **zone** is a named area of the room: a **box** or a **polygon** in plan, between a **Bottom** and a **Top** height. When a source or the listener is inside a zone, modulation routes can react, and through **Host out** another plug-in can react too (for example a footstep sampler that switches from wood to tiles). Zones are part of the scene: they are saved with the project and in `.verbroom` presets, and loading a preset with **Keep I/O** takes the preset's zones like the rest of the room. They change nothing in the acoustics.

![Edit room with four zones: the edited polygon is lit because Source 1 stands inside it](images/manual/zones-edit.png)

*Edit room → Scene → Zones. The edited zone shows its handles; a zone with an object inside is lit (filled, glowing outline, `●` and the object list).*

**Creating zones** (Edit room, Plan view):

- **Box:** click **+ Box** in Scene → Zones (or the box-zone tool on the left rail, key `T`) and drag opposite corners.
- **Polygon:** click **+ Polygon** (key `G`), click the vertices, then **double-click**, press **Enter** or click the first vertex to finish. **Esc** cancels the drawing; `Ctrl+Z` removes the last vertex while drawing. A polygon may be concave but must not cross itself (3–32 vertices).
- New zones span floor to ceiling, get the next free number and colour, and become the edited zone. Points outside the walls are moved onto the room bounds.

**Editing:** click **Edit** on a zone (or click inside it in Plan). Drag a **vertex** (square handle), an **edge** (round handle or the edge itself) or the **inside** (moves the whole zone). The zone and anything that depends on it update live during the drag; each drag is **one Undo step**, and **Esc** during a drag cancels it. In the list you can rename a zone, pick its display colour, set **Bottom / Top** (metres), **Soft edge**, **Hysteresis**, **Enabled**, **Visible**, reorder it with **↑ / ↓**, or **Delete** it (or press `Del` while it is edited). Up to **16 zones** per instance.

**Soft edge and hysteresis:**

- **Soft edge** (`0–10 m`, default `0` = hard): the **In zone** driver fades from `0` at the boundary to `1` once the object is `Soft edge` metres inside (smooth S-curve). Use it for cross-fades; leave `0` for switches.
- **Hysteresis** (`0–2 m`, default `0.05 m`): with a hard edge, an object counts as inside as soon as it touches the zone and only leaves after it is `Hysteresis` metres outside. An object that stands on the boundary or jitters across it does not flicker.
- Fast objects never skip a zone: the motion between two control steps is tested as a segment, so even a 2 cm zone crossed at 100 m/s registers for at least one step. A seek, loop jump or project reload re-evaluates the state from the current position (no stuck state).

**Drivers** (Modulation → **Driver**; **Creative mode only**, like every route):

| Driver | Value | Typical use |
|---|---|---|
| **In zone** (+ **Zone** picker) | `0` outside, `1` inside (soft edge: smooth `0–1`) | switch or cross-fade one thing |
| **Zone index** | `0` outside every zone, else the list number of the first enabled zone that contains the object | several surfaces/rooms on one slot |
| **Distance to zone** (+ **Zone**) | signed metres: negative inside, positive outside (`1000` if the zone is missing or disabled) | approach effects, “getting closer to the stage” |

The route editor shows a **Zone** picker and a live `● inside / ○ outside` readout next to the usual live telemetry. Deleting a zone keeps the routes; they read “outside” until you pick another zone. Disabled zones read “outside”; hidden zones still trigger.

![Route editor: In zone driver with the Zone picker and live inside readout, sent to Mod Out 1](images/manual/zones-route.png)

*In zone → Host output only → Mod Out 1, with the Zone picker and the live `● inside` readout.*

**Footstep foley in REAPER (zone → Mod Out → sampler):**

1. Put Verb Room in **Creative** mode. In **Edit room → Scene → Zones** draw a zone over the tiled area (`Tiles`) and one over the wooden stage (`Stage`).
2. Give Source 1 a path that walks over both (or move it by hand / with automation).
3. Open the **Modulation** tab → **+ Add route**: Source `01`, Driver **In zone**, Zone **Tiles**, Target **Host output only**, **Host out** `1`, Atk/Rel `0 ms` for a hard switch (or a few ms to soften it). Add a second route with Zone **Stage** → **Host out** `2`. For a single selector, use **Zone index** → **Host out** `3` instead, with `In 0…N`.
4. On the sampler (on this or another track), click the parameter that selects the sample set or layer volume → **Param** → **Parameter modulation / MIDI link** → enable **Link from FX parameter** → **Verb Room** → **`Mod Out 1`**; set scale/offset. Repeat with `Mod Out 2` for the second layer.
5. Play: the layer switches when the source enters the zone, with at most one audio block of delay. Do not draw envelopes on `Mod Out 1–16`; they are outputs.

**Limits:** zones drive routes only in **Creative** mode (in **Physical** all routes and `Mod Out` are bypassed and return to `0.5`); up to **16 zones**; host outputs follow with **up to one audio block** of latency; Verb Room can also send **MIDI** notes or CC (see [MIDI out](#midi-out)); zone occupancy is not a host parameter of its own. The **Classic UI** shows a short zone list on the **Space** page (Enabled / Visible / Delete) but no zone drawing; zones are kept in the project.
<a name="midi-out"></a>

#### MIDI out

Any modulation route can also send **MIDI notes or CC** to the next plug-in on the track (for example a sampler that plays footsteps). Open the route in the **Modulation** tab or the floating editor and pick a **MIDI out** mode (in the compact dock, click **MIDI**). **Off** (the default) sends nothing; a route without MIDI is stored exactly as before.

| Mode | What is sent | Settings |
|---|---|---|
| **Gate** | note-on when the route output rises to **Thr**, note-off when it falls below **Thr − Hyst** | Ch, Note, Thr, Hyst, Vel (or **= value**) |
| **Trigger** | one note of fixed length on every rise above **Thr** | Ch, Note, Thr, Len ms, Vel |
| **CC** | the route output scaled to **Range** `lo…hi`, sent only when the value changes | Ch, CC number, Range |
| **Index** (keyswitch) | with **Zone index**: zone `N` plays note `Base + N − 1` and holds it while the object stays there; outside every zone nothing is held. Optional **program change** = `N` | Ch, Base, Vel, Program change |

The route row shows the note name (middle C = **C3** = `60`) and a live indicator of the **last message sent**. Each edit is one Undo step; routes with MIDI are saved in the project, in `.verbroom` presets and survive **Keep I/O**.

**Footstep foley in REAPER (zone → MIDI note → sampler):**

1. Put Verb Room in **Creative** mode and draw zones (`Tiles`, `Stage`) as described above; give Source 1 a path across them.
2. In the same FX chain, insert a sampler **after** Verb Room (for example ReaSamplOmatic5000 with a tile step on note `C3`, or a multi-sample instrument with one sample set per note).
3. Add a route: Source `01`, Driver **In zone**, Zone **Tiles**, Target **Host output only**, **MIDI out** = **Gate** (or **Trigger** for one hit per entry), Ch `1`, Note `60`. For one instrument with several surfaces, use **Zone index** with **MIDI out** = **Index** and **Base** = the first keyswitch note.
4. **Press Play.** Verb Room sends MIDI only while the host transport plays; the sampler on the next slot receives it.
5. If your host or sampler ignores MIDI coming from an effect, use the **Mod Out** route described above (`Link from FX parameter`), or a small MIDI-generating script (in REAPER a JSFX) linked to `Mod Out`.

**Routing in REAPER (verified on Windows):** If the sampler you want to control is on a separate track that does not send audio back into the Verb Room track, a normal REAPER send is enough: set the send to **Audio: None, MIDI: all**. The case that needs a workaround is a feedback loop: the sampler's audio feeds Verb Room (sampler track → Verb Room track), and Verb Room's MIDI has to go back to that same sampler (Verb Room track → sampler track). REAPER would not route this with ordinary sends, and enabling REAPER's internal-feedback option in the preferences did not change this in testing. The setup that worked uses the MIDI loopback built into Windows:

1. **Preferences → Audio → MIDI Devices:** enable **Output** for *Default App Loopback (A)* and **Input** for *Default App Loopback (B)*. They work as a pair: what is sent to A comes out of B. If nothing arrives, swap them.
2. On the Verb Room track, set **MIDI Hardware Output** to *Default App Loopback (A)*.
3. On the sampler track (for example "Steps"), set the **MIDI input** to *Default App Loopback (B)*, **All channels**, and force MIDI.
4. Right-click the sampler track's red record-arm button and choose **Monitor input** (or *Record: disable (input monitoring only)* if you do not need to record).

A third-party virtual MIDI loopback program did not work on the tester's Windows system (the cause was not investigated); the Windows built-in loopback above did. MIDI delivery therefore depends on the host's and the operating system's routing, not on Verb Room: the plug-in always emits the events on its VST3 MIDI output.

**Rules and limits:**

- MIDI is generated only in **Creative** mode and only while the **transport plays** (a host without transport information counts as playing). Physical mode, stop, seek/loop jump, bypass, project or preset load, a removed/disabled route and a changed channel/note **release every held note** with a note-off — never with "All notes off" (CC 123), so other MIDI on the track is left alone.
- Two routes that hold the same note on the same channel share it: one note-on, the note-off when the last route lets go. CC values are sent once per change and never twice in a row for the same controller.
- **Latency:** messages are stamped at the end of the 128-sample control step that produced them (at most **128 samples**, about 2.7 ms at 48 kHz), plus the usual one-block delay of the route.
- Verb Room generates MIDI and does not pass incoming MIDI through. The JUCE VST3 smoke host verified the event output bus and note/CC delivery, and the route from Verb Room back to the sampler that feeds it audio was tested in REAPER on Windows through the Windows MIDI loopback (see above). Other hosts and real macOS/Linux systems remain unverified for 0.4.0. The release ships VST3 builds only.


#### Known limits

- Rate is specified exclusively in hertz (**Hz**); **host-tempo sync** (musical divisions) is not implemented.
- **Classic UI** does not expose the modulation matrix or Path LFO controls; use the web editor to configure them.

<a name="baking"></a>

## 8. Baking explained

**Bake path**, in the **Bake late tail** row, precomputes a late-tail table so the reverb follows movement as it happens. For supported drawn paths, press **Bake path** directly. For movement driven by REAPER, use **Capture DAW pass for Bake** in **Bake late tail**, play the movement once, press **Stop**, then press **Bake path**. Bake is unavailable while any [Scene States (Preview)](#scene-states) key defines a material override (**Bake paused: Scene States**); existing baked tables are kept and resume once overrides are removed.

### What you hear

Direct sound and early reflections already follow the live poses. The late tail costs more to trace, so during motion the plug-in estimates it using the existing tail. When the poses stay steady for about **0.4 seconds**, the engine schedules one accurate rebuild for the settled pose. The rebuild and transition take additional time. Without a bake, the tail during movement can differ audibly from the final settled tail.

With a bake, the plug-in traces samples along the movement ahead of time and uses their table to guide the late-tail estimate during matching playback. You can hear the tail follow the route before the objects stop. There is still a transition to the accurate tail at the settled pose.

<a name="bake-decision"></a>

### Do I need to bake, and how?

```mermaid
flowchart TD
    A["Does anything move?"] -->|No| B["Play without a bake"]
    A -->|Yes| C["Does the late tail need to follow during movement?"]
    C -->|No| B
    C -->|Yes| D["Can enabled paths describe the full motion?"]
    D -->|No| E["Capture DAW pass for Bake → Play once → Stop → Bake path"]
    D -->|Yes| F["Do the listener and sources move independently, or does a Look at target move independently?"]
    F -->|No| G["Bake path"]
    F -->|Yes| H["Use one Group and Bake path, or follow the DAW-pass capture workflow"]
```

| My situation | What to do |
| --- | --- |
| Nothing moves, or the live estimate sounds fine | Play without baking. Let a static pose settle. |
| One source moves on a drawn path | Enable it and press **Bake path**. |
| Several sources move on independent paths and the listener stays put | Enable the paths and press **Bake path**. The bake can compute tables for independent sources. |
| Only the listener moves on a drawn path | Enable it and press **Bake path**. |
| The listener and sources move together | Put all moving paths in one **Group**, automate its driver, and press **Bake path**. |
| The listener moves while sources move on independent paths | Put every moving path in one **Group** and bake, or follow the DAW-pass capture workflow below. |
| Motion comes from REAPER XYZ or angle envelopes alone | Use **Capture DAW pass for Bake**, play once, press **Stop**, then **Bake path**. Replay the same movement. |
| A moving object's **Look at** target moves independently | Put both paths in one **Group** and bake, or follow the DAW-pass capture workflow below. |
| A moving **Manual** object also has angle automation | Bake the path/group, or bake a recording for independently driven motion. Without azimuth keys, a changing live manual angle does not drop the table (direct and early sound still turn live); with active azimuth keys, the key curve is baked into the table. |
| AmbiX or a large scene | Choose the workflow by how objects move. Allow more time for tracing, especially with more sources, outputs, or rays. |
| The room uses Scene States with material overrides | Bake is paused (**Bake paused: Scene States**). Use live Scene States tails, or remove overrides to re-enable Bake. |

<a name="bake-workflows"></a>

### Bake drawn paths

1. Draw and enable each path. If the listener and one or more sources move, give every moving path the same **Group**. Set the movement windows, easing, and orientation. Set up the REAPER envelope for the independent path or Group driver, then check the motion with **Position**.
2. Stop playback and finish editing. Set the layout and tail quality you intend to use. Press **Bake path** in a moving object's **Path** section.
3. Wait while the bake progresses. **Baked** means the table is ready. **Baked (approx.)** also has a usable table, with intervals outside the error tolerance.
4. Play the passage and check **Tail** under **Listen · solo** while the objects move. Return to the full mix afterward.

*Browser-harness capture before baking an independent drawn path. Use Bake path in the Bake late tail row.*

![Separate recording and bake controls with the drawn path marked Baked](images/manual/bake-status.png)

*Browser-harness capture after a simulated bake of the drawn path.*

### Capture a REAPER pass, then bake it

**Capture DAW pass for Bake** is available with **Motion** off. It collects poses for the bake while REAPER plays. To write an envelope in REAPER, use the path drag or envelope tools above.

Use this when live host automation supplies the movement, or when the moving listener or a moving Look at target cannot use the same Group. **Bake source** shows what **Bake path** will use. Bakeable drawn paths take priority. The recording is used when drawn paths are blocked or absent. For a pass driven by XYZ or angle alone, disable competing drawn paths. The recorder can capture angle-only changes. Check **Tail** after baking to hear how closely it follows a Manual turn. Keep independently moving paths enabled when REAPER drives those paths during recording.

1. Park REAPER just before the movement. In the source or listener **Path** section, press **Capture DAW pass for Bake** in **Bake late tail**. The button changes to **Armed - Stop**.
2. Press Play in REAPER. Run through the movement once, with the plug-in receiving processing blocks. The button shows **Recording N - Stop** as pose samples accumulate.
3. At the end press the plug-in's **Stop** on that same recording button. Stop REAPER and check for **Recorded N - Capture again**.
4. Check **Bake source** for `recorded automation (N samples)`. The highlighted `Recorded - now press Bake path to compute the tail` means the capture is ready. Press **Bake path** (or **Bake again** if shown) in the **Bake late tail** row and wait for **Baked** or **Baked (approx.)**.
5. Return to the start and play the same envelopes and movement. If you change the route or relative timing used in the pass, use **Capture again**, play it through, and bake the new recording.

### After an edit, saving, or stopping a job

| What changed | What to do |
| --- | --- |
| Room geometry, materials, absorption/size, output layout, or tail quality | An affected table can become **Outdated**. Finish the edits and press **Bake again** for the new room and settings. Re-record if the actual captured poses or motion have changed. |
| Drawn path, timing window, key, laps, Group, or orientation setup | Check the new movement and press **Bake again** if its table is outdated. |
| Source set, point layout, or stationary participants in the baked context | Check the new routing/poses. Re-bake affected paths. Capture the pass again if its source set or motion no longer matches. |
| REAPER envelope for Position only | Timing the same drawn motion against the song can reuse the table. For a recorded pass, re-record if the sequence of poses no longer matches. |
| Live angle in **Manual** on a moving path | Playback can keep using the table. A drawn bake samples Manual at the angle used when requested. A recorded bake uses captured angles. Re-bake or re-record if you want different angles represented in the table. |
| Undo or reuse an earlier room/path configuration | A compatible table can return from cache. Check the displayed status before baking again. |

**Cancel** stops the ongoing bake. **Clear bake** discards all baked tables and keeps the drawn paths and recording. **Discard** (in **Bake late tail**) stops any armed or ongoing capture, discards the recorded automation, and removes any bake made from it. Drawn-path bakes are preserved by **Discard**. **Bake again** computes a replacement for the current scene and movement. **Clear** in the draw controls removes the selected path.

A project can restore a matching baked table and its recorded pass. A `.verbroom` can restore compatible tables for drawn paths. Share the project when the recipe depends on a recorded pass, because `.verbroom` omits the captured poses. A table that is too large to store, a table for a different context, or an earlier table for a moving Manual participant may need to be baked again. Tables from 0.2.0 always need one fresh bake. Check the status after reopening.

<a name="bake-status"></a>

### Bake and recording messages

The inspector shows the path state. The footer adds job-wide progress and reasons. Names, percentages, and counts vary with the scene.

| Inspector or footer text | Meaning and action |
| --- | --- |
| `Not baked` | No usable table for this path. Play as-is or press **Bake path**. |
| `Baking N %` / `Baking path · NAME · N %` | The request is active. Wait for the reason or progress to change, or press **Cancel**. |
| `Tracing stations - D/T stations` / `Refining path - D/T stations` | The worker is tracing sample poses or refining intervals. It can spend time at a single count. |
| `Baked` / `Path baked` / `NAME baked` | The table is current. Play the motion. |
| `Baked (approx.)` / `Path baked (approx.)` / `N intervals above tolerance` / `Some intervals exceed tolerance` | The table is usable, with some intervals above tolerance. Listen through the transitions. |
| `Look at path sampling relaxed xN (station cap)` | Sampling a Look at path reached the station budget. Listen to the sections with rapid turning. |
| `restored from the saved project` / `restored after undo` | A matching saved or cached table was recovered. Check the status and play. |
| `bake not stored: too large` | The current table can be used in this session. Expect to bake again if the project or preset cannot store it. |
| `Outdated` / `Room, quality or path changed - bake again` / `Room, quality or recorded pass changed - bake again` / `Path needs a new bake` | The table no longer matches the current setup. Finish the edits, then bake again. |
| `Not baked · Cancelled` / `Not baked · Cancelled · Cancelled` / `Path bake cancelled` | The job stopped at your request. Start a fresh bake when ready. |
| `A room is loading` | The room is still loading, so the command is unavailable. Wait for the room to finish loading and try again. |
| `Cannot bake` | The requested motion needs a valid path setup or a recording. Read the reason below. |
| `Enable a path or record a pass before baking` | Enable a path with at least two points, or capture a usable pass. |
| `Cannot bake uncoupled moving listener with sources - assign them to one Group or record a pass` | The listener moves independently and other paths move too. Group every moving path or record the pass. |
| `Cannot bake uncoupled paths alongside a moving listener - couple all moving paths in one Group or record a pass` | The listener is grouped but some other moving paths are outside that group. Group them all or record the pass. |
| `Look at target moves independently: OWNER looks at TARGET; put both paths in one Group or record a pass` | The target has independent motion that the drawn bake cannot represent. Couple them or record. |
| `Bake failed` / `Bake failed - resource or tracing error` | The job could not finish tracing or allocating resources. Try again with a smaller ray budget or scene. Include the reason if it recurs. |
| `Late energy unavailable - bake could not finish` | Tracing did not supply usable late energy for the table. Check room geometry, heights, and source/listener placement. |
| `Bake source: drawn paths (Group N)` / `Bake source: drawn paths (independent)` | Bake will use the enabled paths, as a single named group or as independent bake groups. |
| `Bake source: recorded automation (N samples)` / `Bake source: nothing to bake` | Bake will use the capture in the first case. In the second, draw a supported path or record automation. |
| `Recording kept, not used: drawn paths are baked instead. Press Discard if you do not need it.` | The capture is still saved with the project. Bake uses the drawn paths. |
| `Live motion is outside the baked recording - estimating the tail` | Current poses fall outside the baked recording's coverage. The live estimator takes over there. Replay the original motion or record it again. |
| `Recorded - now press Bake path to compute the tail` | A recording is ready and selected as the bake source. Start the bake manually. |
| `Armed - Stop` | The recorder is armed. Start playback to capture motion, or press its Stop to cancel. |
| `Recording N - Stop` | Poses are being captured. Press the plug-in's Stop at the end of the movement. |
| `Recorded N - Capture again` | A capture exists. Check **Bake source** before baking it, or click the recording button to replace it. |
| `Bake paused: Scene States` | At least one non-base Scene State key has a material override. **Bake path** and **Capture DAW pass for Bake** are disabled; any existing baked table is preserved and applies again once overrides are removed if the room and path still match. |

| Waiting message | Meaning and action |
| --- | --- |
| `Updating the tail after a timeline jump` | The engine is handling a seek. Leave the playhead in place and wait. |
| `Rebuilding the room` | The editor or quality change is still being applied, or the ordinary tail rebuild has priority. Finish edits and wait. |
| `Updating the tail for settled poses` | The ordinary rebuild is updating the reference tail for the settled poses. Wait for it to finish. |
| `Waiting for listener and source poses to settle` | A pose needed for the bake is changing. Stop scrubbing or moving objects and give them a moment to settle. |
| `Waiting for poses at the new room size` | A Size change is waiting for poses at the applied scale. Let the change finish. If this specific message persists with the transport stopped, briefly run playback so the host supplies fresh poses, settle, and retry if needed. |
| `Waiting for settled rebuild` / `Waiting for poses to settle` | Earlier-build wording. In 0.2.2 the footer gives the more specific messages above. After a room edit or replacement, the stopped-host bake should complete without needing Play. |

Large rooms can take **about 1–2 minutes on the development machine**. One measured bake finished in about 111 seconds. Time varies with scene complexity, quality, output layout, CPU, and background load. The worker pool runs at lower priority. Leave the scene still and keep other CPU-heavy jobs quiet while you wait.

<a name="bake-examples"></a>

### Worked examples

These are practice setups. Distances and times are example values. The browser figures illustrate the corresponding controls and axis.

1. **Car past a building.** Place a mono engine track on input 1. In a building-side scene, use Plan and mark three points along the road at roughly 0, 6, and 12 m from the start, at a height of 1 m. Keep the listener still near the facade. Use **Enabled**, leave **Closed** off, and automate **Source 1 Path position** from 0% to 100% over three seconds. Use [the idle controls shown above](#bake-workflows) to press **Bake path**, wait for **Baked**, then compare **Tail** under **Listen · solo** over the approach and departure.

   ![Three points along a 12-meter car path past a building in Plan view](images/manual/car-path-plan.png)

   *Browser-harness capture with test geometry. The car follows the orange path and the listener is placed at the facade.*

2. **From podium to row 6.** Load the VSL Grand Hall Conductor preset for the starting perspective and leave the stage sources still. Draw a listener path from the podium to a spot in the audience area that you choose. "Row 6" is only an illustration: the presets contain no seats or numbered rows. For example, use three points, a starting ear height of 1.9 m, a seated endpoint of 1.2 m, and a five-second **Listener Path position** ramp. Check the scene's actual heights and choose a route clear of surfaces. Select each node to enter its Z height in the path editor. The separate Audience preset gives a fixed audience perspective. Bake the single listener path after the output layout and routing are set.

   ![Independent listener path on the Position timeline](images/manual/listener-path.png)

   *Browser-harness capture of the three-point listener example on test geometry. The timeline shows Position, and the five-second ramp belongs in REAPER.*

3. **Walking voice and listener.** Give the voice three points over about 4 m and the listener three over about 3 m. Put both enabled paths in **Group 1**, set the listener's **Start %** to 25, and keep **End %** at 100. With the voice as Source 1, its Path position drives both. Ramp it over four seconds. Choose **Manual**, select **Human Voice · Sentence (TH Köln)** in **Instrument**, and automate **Source 1 Azimuth** from −30° to +60°. Bake the Group and compare the **Tail**, **Direct**, and **Early** solos separately. The live turn is heard through the direct and early components.

   ![Manual Orientation and Group 1 Coupling in the source inspector](images/manual/orientation-and-group.png)

   *Browser-harness capture with test paths. Compare the distinct starts in the [Group timeline figure](#movement).*

4. **Capture a DAW pass for Bake.** Disable the path for a mono source and automate **Source 1 X** from 1 m to 5 m over two seconds with Y and Z held constant. Give the listener its own independent Y envelope if desired. Press **Capture DAW pass for Bake**, play the envelopes once, then press the plug-in's **Stop**. Check the highlighted hint and press **Bake path**. Replay the same envelopes. If you change them, check for `Live motion is outside the baked recording - estimating the tail`.

<a name="bake-faq"></a>

### Baking FAQ

- **Bake does nothing or stays at 0%.** Read the reason. Check that a path is enabled or that **Recorded** shows a usable pass. Finish room edits, stop scrubbing, and wait for the rebuild. Since 0.2.3 a room edit or replacement can bake with transport stopped. If a small, closed room never starts tracing, report the exact banner and the edits that preceded it.
- **Outdated all the time.** Check for live changes to geometry, size, absorption, quality, route, or stationary participants. Choose the final settings before baking. Check for a table from an earlier build after opening a project or preset. For a recording, verify that the pass still represents the motion.
- **The tail changes when movement stops.** One accurate rebuild at the settled position is expected. In a development test of one scene, the broadband change was about **+0.4 dB** with either bake workflow and **−8.6 dB** without one. Those values describe that scene and measurement. A conspicuous change with Bake warrants checking table use and the recorded-pass status.
- **The baked tail ignores my azimuth turn.** Without azimuth keys, the table uses the angle sampled when baking a drawn path (or captured during a recorded pass) while direct and early sound turn live, so changing the Manual angle does not drop the table. To make the baked tail follow planned turns on a drawn path, add **Azimuth keys** before baking.
- **Baking is very slow.** Bake time grows with the size of the room. In practice, rooms assembled from overlapping or unjoined volumes take noticeably longer, so check that a room intended to be enclosed has joined corners and no unintended openings. Large scenes, high ray budgets, many outputs, and background CPU load can all increase the wait. Try **Preview** quality while checking the setup and bake at the final quality for the mix.
- **How do I clear or replace a bake or a recording?** **Discard** removes the capture and its bake. **Clear bake** clears tables and keeps paths and the recording. **Cancel** stops a running bake. **Bake again** computes a new table after an edit.
- **Do I have to bake?** For a static room, play it normally. For motion, listen to the live estimate and bake when the late tail needs to track the passage more closely.

<a name="presets"></a>

## 9. Presets and sharing

Use **Save** to make a complete `.verbroom`, and **Load file** to open one. The file contains geometry, materials, Scene States (state control, keys, material overrides, and `st1–st4` values), source and listener settings, paths, mix parameters, output setup, tail quality, and eligible baked tables. The user library is in the Documents folder under `SBP/Verb Room/Rooms`. Saved presets appear in the room menu. The host project holds your sends, pin assignments, tracks, envelopes, and any instrument instances you set up. Sample libraries are supplied separately.

Built-in choices include **Chamber hall - audience, row 6 (chamber orchestra)**, VSL Grand Hall presets for **audience** and **conductor**, outdoor templates **Forest (open clearing)** and **Forest (dense canopy)**, and the **Studio door (Scene States, Preview)** demo preset. The downloadable packages also include the VSL Grand Hall Audience and Conductor preset files. Both VSL presets use 32 stereo groups over inputs 1–64, with the same hall and different listener viewpoints. Turn **Keep I/O** off to load the full routing. Leave it on to try another room with your current source formats, assignments, and output layout. Poses, mix settings, Scene States, `st1–st4` values, and `sceneState` modulation routes belong to the room and import with the preset under **Keep I/O** (poses and mix settings import by source index). See the [preset guide](Presets_0.1.10_en.md) and [orchestra routing notes](Orchestra_presets.md).

**Load file** also accepts older `.txt` scenes. They describe geometry (and optionally Scene States stored as `#@verbroom-editor-v2` `stateAxis`, `stateKey`, and `stateSet` records, also carried inside `.verbroom` format 2 `sceneText`; 0.6.x builds ignore them and play Key 0, though re-saving in an older build drops Scene States). Set up sources, routing, and mix in the plug-in and save as `.verbroom` for complete exchange. Older `.verbroom` files and saved projects still load. Check the bake status after loading and remember that reselecting a built-in room brings in that version's defaults. Before sharing, check for unintended **Mute** or Solo states and test the preset in a fresh instance.

**Export IR** generates static 32-bit float WAV impulse responses and a text description (`_room.txt`) of the room. Use the adjacent **▾** menu to choose **Mode** (**Per point (flat)** as individual WAVs in the target folder, **Per point by stem folders (Out 1–4)** sorted into `Out1/`–`Out4/`, or **Per stem mix WAV (Out 1–4)** as a linear `<base>_OutN.wav` sum per occupied stem bus including synchronized `Dry Fold down`) and **Stem** filter (**All stems** or a single **Out 1–4** bus; stem export modes also list `# Stem Out N` sources inside `_room.txt`). Position the listener and sources (and set **Scene State 1** in scenes with Scene States—offline export waits for the state bank and renders the current state's blended direct, early, and tail response) before exporting; the snapshot excludes LFE. Save a preset or project to share editable motion.

<a name="performance"></a>

## 10. Settings and performance

- **Output / microphones** contains **Layout**, **Microphones**, **Show microphone array to scale**, and **Radius**. Check **Rendered / host** and the output meters when setting up surround.
- **Tail · convolution** contains **Quality**, **CPU Mode**, **Tail rays**, and **Adaptive**. **Preview · 12,000**, **Mix · 48,000**, and **Render · 192,000** set the base ray budget. **Tail rays** sets it manually (8,000–384,000). With any other value the **Quality** menu shows **Custom**. **Adaptive** allows bounded refinement. Changes in quality can invalidate a bake.
- <a name="cpu-mode"></a>**CPU Mode** is in **Settings → Tail · convolution**, next to **Quality**, and under **Decay** in Classic UI. On slower computers, choose **Eco 1** to reduce the cost of early reflections or **Eco 2** for a little more headroom.
  - **Full** is the default and renders the full early reflection field.
  - **Eco 1** drops the weakest early reflections and keeps the direct sound, diffracted arrivals, and the first eight reflections. CPU use was about 15–20% lower in the reference measurements.
  - **Eco 2** drops more weak reflections and uses linear delay interpolation after 12 ms for reflections on non-coincident receivers. Savings depend on the room and layout. Early reflections prepared for Scene States with acoustic overrides retain their taps.
  - CPU Mode switches while audio is running and keeps the current reverb tail. The DAW project saves the selection, and projects saved before 0.8.0 open in **Full**. CPU Mode is not a host parameter and is not written to `.verbroom` files. Loading a `.verbroom` preset, recalling an A/B snapshot, or auditioning a Scene State keeps the current selection.
- **Physics** has **Edge diffraction**. The **Array / host** column has **Keep processing during silence**, which is off by default. REAPER can stop calling a silent plug-in after the reported tail. An alternative is the plug-in's REAPER **Compatibility settings → Ignore plug-in reported tail size**.
- **Theme** has **Accent**, **Background tint**, **Tint strength**, viewport palettes and per-element colors, an **Energy palette**, **Material-class colours instead of theme roles**, and **Source colours instead of theme role** (colour source markers, multi-channel points, and labels by per-source colour in the 2D/3D viewport). **Mouse wheel changes values (Alt+wheel always does)** is off by default to protect values when scrolling. **Classic UI** is in **Theme** on supported platforms.

For large sessions use **Physical**, especially with third-order AmbiX. Try the lower ray budget while editing and restore the mix budget before your final bake. Leave enough host buffer headroom and check for dropouts at the project sample rate. If playback breaks up, raise the REAPER audio device buffer and try again. A 128-sample block at 48 kHz leaves about 2.7 ms for that block, and a 1,024-sample block leaves about 21 ms. These figures describe block duration. In scenes with [Scene States (Preview)](#scene-states) at **96 kHz / 128** with many points and third-order AmbiX, active blending between keys runs two tail convolutions in parallel and approaches the block budget until pausing for ≥100 ms collapses back to 1× load. With 0.2.2 the matching recorded-pass workflow was tested with different block sizes. Allow the engine to rebuild and check the bake status after changing the sample rate.

<a name="slow-cpu"></a>

### Performance on slower CPUs

Verb Room models the direct sound, the early reflections of every source and a diffuse tail. Scenes with many sources and groups are the heaviest, for example a large hall with 32 stereo groups such as **VSL Grand Hall**. In our measurement the biggest share of block cost goes to the direct sound and early reflections, with more than half of the block time in such scenes. The tail is not the main cost.

If playback crackles on a slower processor, especially at 256 samples and 48 kHz, check whether REAPER is processing the track live. A track is processed live while its MIDI editor is open, or while it is armed or recording. REAPER then cannot render its effects ahead of time, so Verb Room has to finish inside a single audio buffer.

- **Allow Anticipative FX** on the track that hosts Verb Room, and do not arm that track. Record the dry signal first and add the room afterwards.
- Use a **512–1,024-sample** buffer while mixing, and the small buffer only for tracking.
- Use fewer simultaneous sources and groups, and simplify the room (fewer walls and points).
- Lower the ray budget in **Tail · convolution** while editing, as described above.
- Switch **CPU Mode** in **Settings → Tail · convolution** to **Eco 1** (or **Eco 2** for heavier scenes) to reduce early-reflection CPU load without losing room presets or A/B settings, then return to **Full** for critical offline renders if needed.

0.8.0 also made early reflections cheaper in **Full** mode without changing the sound: on our 27-group test scene with Decca and ORTF outputs, mean block time on performance cores of an i7-14700KF fell by about 6–10 %, with smaller or no gain on efficiency cores. Further reductions are on the [Roadmap](Roadmap_1.0_en.md). No dates are promised.

<a name="troubleshooting"></a>

## 11. Troubleshooting and known limits

| Symptom | What to check |
| --- | --- |
| REAPER cannot find Verb Room | Copy the complete bundle into a scanned VST3 directory and rescan. Check OS, CPU architecture, and, for the default Windows build, AVX2/FMA support. |
| No sound or missing channels | Trace the clip’s send through the `Sources`–`Sources 32` input pins (`Plug-in bus size = 2` for stereo pairs), then check **In** and **Format**. Check the output pins and enable the required stem buses. A source assigned to a disabled `Out 2–4` bus plays through `Out 1`. Check Mute, Solo, **Dry**, **Mix**, **Layout**, and **Rendered / host**. Start with one input on `Sources` and a stereo output on `Out 1`. |
| Windows opens the classic editor | Check WebView2 Runtime and the saved editor choice. **New UI** appears when available. **Diagnostics** in **Theme** gives web-editor details when accessible. |
| macOS rejects the downloaded bundle | The bundle is ad-hoc signed and lacks notarization. For a trusted project download, try Finder's **Open** or remove quarantine from that bundle. Use the path you actually installed below. |
| Linux scanner fails | Check the VST3 path and library compatibility. The Ubuntu 24.04 target needs glibc 2.39 or newer and uses the classic editor. |
| Host keyboard shortcuts stop working in the macOS web editor | Click outside the editor before using shortcuts intended for the host. |
| **Bake paused: Scene States** or **Unavailable** (256 MB budget) | Material overrides pause Bake while active (saved tables are kept). If resident Scene States memory exceeds 256 MB, shorten tail length, use 2 keys instead of 3, or lower channel count/sample rate. See [Scene States (Preview)](#scene-states). |

```sh
xattr -dr com.apple.quarantine "$HOME/Library/Audio/Plug-Ins/VST3/Verb Room.vst3"
```

With more than four sources, early reflections update in batches and glide between updates during motion. The geometry is **2.5D**, with vertical walls and horizontal surfaces. Low-frequency wave modes are outside this model. The late tail is a statistical estimate, and the Energy analyzer shows modeled coverage with unit excitation. Treat the readouts as model diagnostics and audition the scene in the session.

Version 0.8.1 is verified through isolated Windows x64 Release regression, tail-trace, CPU Mode, Motion (including the pose graph), Scene States and Listener-link engine/plugin/contract/WebView suites, and host VST3 smoke checks. Earlier REAPER verification by the owner covers pre-release 0.6.1, 0.5.3 timeline and automation changes, and releases through 0.5.2 (including 64-channel output bus in 0.3.1, `Mod Out` parameter linking in 0.3.0, MIDI feedback loopback in 0.4.0, clutter visibility + `OUT 2–4` indicators in 0.5.1, and Decca Tree / Spaced AB, Forest presets + Echo Portals, header A/B compare, Per-Stem IR export, widened Sources rows, and Theme source-colour toggle in 0.5.2), while 0.6.2 was verified through isolated Windows x64 regression and transition suites. A community tester tried 0.2.0 on a real Mac. Real-host testing on macOS and Linux machines, as well as performance on older four-core systems, remains open. [0.8.1 release notes](Release_0.8.1_en.md)

<a name="reporting"></a>

## 12. Reporting problems

Include the Verb Room version and editor, OS, CPU, DAW and version, sample rate, block size, routing and output layout, and the room or a shareable `.verbroom`. For a bake issue, give the exact banner and button sequence, transport state, and whether you used drawn paths or a recorded pass. For DAW automation, include the relevant envelopes or a minimal project with the issue. [Report a problem on GitHub](https://github.com/Bodzijun/sbp-verb-room/issues).

Verb Room is distributed under **AGPL-3.0** and uses JUCE under its AGPLv3 option. Built-in measured profiles carry **CC BY 4.0** credits. [License](https://github.com/Bodzijun/sbp-verb-room/blob/main/LICENSE) · [Directivity attributions](../THIRD_PARTY_DIRECTIVITY.md) · [Project page](https://bodzijun.github.io/sbp-verb-room/) · [Support on Ko-fi](https://ko-fi.com/s/405ebacfcc).

<a name="glossary"></a>

## 13. Glossary

| Term | Meaning |
| --- | --- |
| **Physical / Creative** | Play the modeled room or apply the creative sound overrides. |
| Early reflections | The first distinct reflected paths from the source to the listener. |
| Late tail | The dense reverberation after the early reflections, modeled statistically. |
| RT60 | Estimated time for sound energy level to decay by 60 dB. |
| Directivity | How a source radiates or a receiver responds in different directions. |
| AmbiX | Ambisonic output in ACN order with SN3D normalization. |
| Group | Enabled movement paths sharing one Position driver. |
| Path | The editable movement curve and its timing settings. |
| **Endless (∞)** | Transport-locked continuous circulation along a closed path at constant speed (`Period s` / `m/s`) without a lap count. |
| **Motion modulation** | Creative-only routing from spatial/motion drivers through custom curves to source or mix targets. |
| **Path LFO** | Built-in low-frequency oscillator (`0.05–8 Hz`) modulating an object's **Position** along its drawn path in Creative mode. |
| **Path wander** | Creative-only deterministic smooth random displacement across the path (horizontal and vertical), clamped inside the room. |
| Bake | Precompute a late-tail table along motion so playback can use it as the objects move. |
| Recorded pass | Poses captured while the DAW plays, available to the bake engine. |
| Settle | Stay at a stable pose long enough to schedule the accurate late-tail rebuild. |
| **Scene States (Preview)** | Up to 3 discrete room material states along **Scene State 1** (`st1`), blended smoothly in real time without rebuilding room geometry. |
