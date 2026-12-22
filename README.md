# StartPos Practice

A Geode mod for Geometry Dash that records player paths from the pause menu, imports saved macros, and generates practice Start Positions.

## What it does

The mod creates two kinds of practice positions when you click **Place SPs** in the editor:

- **Section positions:** detected from groups of gameplay objects and meaningful gaps between them, then normalized to 7–15-second lengths. Each generated Start Position is placed at the actual start of its resulting section.

Generation is manual: opening a level does not change it. The editor has **Load** and **Place** controls arranged horizontally to the left of the right-hand tool column. Load opens a file picker for a JSON macro; Place generates the positions. Recording is controlled from the playtest pause menu, so it no longer takes up space beside the editor tools. Existing Start Positions are preserved, and the mod checks for an existing Start Position near each suggestion before creating another one.

## Recording a player path

1. Start a level or an editor playtest and pause it.
2. Click **Record** in the pause menu.
3. Resume and play. The recorder samples the live player position after each gameplay-layer update.
4. This also works in practice mode. Samples collected before and after checkpoint respawns are retained; when an X position is revisited, the latest pass is used.
5. Pause and click **Stop Rec**. A system **Save File** dialog lets you choose the folder and filename. JSON is appended when no extension is supplied.
6. If you cancel the dialog or the write fails, the recording stays in memory and the pause-menu button changes to **Save Macro**, so you can retry without recording again.

The suggested starting location is the mod's `macros` folder, but the user can choose another destination. The saved path is loaded into the current editor session, so you can return to the editor and click **Place** immediately. You can also use **Load** to import a saved JSON file later.

Recording uses the active gameplay-layer instance directly and samples from `GJBaseGameLayer::update`. It does not depend on the global `PlayLayer::get()` accessor.

## Importing ToastyReplay GDR JSON paths

StartPos Practice can read ToastyReplay GDR JSON files when they contain CBS playback anchors. Those anchors store player 1's X/Y state.

1. In ToastyReplay, set **Input Accuracy** to **CBS** before recording.
2. In the recording-format selector, choose **GDR JSON** (not TTR3 and not binary GDR).
3. Record the level and save the macro.
4. In the editor, click **Load** and select the resulting `.gdr.json` file.

**Important:** ToastyReplay only writes these position anchors for non-Vanilla accuracy modes such as CBS. A Vanilla GDR JSON file contains inputs but may not contain a player path, so it will not help this importer. StartPos Practice reads the anchor positions; it does not replay the macro.

The current ToastyReplay release metadata lists Geometry Dash 2.2081 and Geode 5.8.1. This project targets Geometry Dash 2.2091 and Geode 6.1.0, so ToastyReplay compatibility with that newer game build is not confirmed. Its repository is archived, and you should not assume it will install or work on every setup. See the [ToastyReplay repository](https://github.com/ToastexGD/ToastyReplay) and [GDR extension format documentation](https://github.com/GMDPLUTONIC/DGReplayFormat).

Other recorders that only save button press/release events (for example, `.gdm` input macros) do not contain the positions StartPos Practice needs.

## Section-based Start Position placement

Clicking **Place** detects gameplay sections from the level's object layout. It does not divide the level into fixed percentages or evenly spaced timestamps.

1. The planner considers gameplay-relevant objects: hazards, interactive objects such as orbs and pads, and mode-transition portals. Decoration and ordinary solid blocks are ignored.
2. A natural section starts at the first gameplay object after a meaningful gap in activity. A transition portal can also mark a section change. The Start Position is placed at that object's exact X coordinate; it is not moved backwards to add a lead-in.
3. Sections shorter than **7 seconds** are merged with a neighboring section. When both neighbors are possible, the weaker boundary is removed, while avoiding a merged section longer than 15 seconds when possible.
4. Sections longer than **25 seconds** are split. The planner searches the allowed 7–15-second interval for a gameplay-object start with low nearby object density, favoring gaps and mode transitions. If no gameplay object exists in the interval, it searches the native timeline for a low-activity point.
5. For verified levels, object X positions are mapped back to time using the editor's native `posForTime()` mapping (inverted with a bounded search). For unverified or legacy levels, duration is estimated from level length using an approximate horizontal speed.
6. The level's normal starting point is section one, so the mod adds one Start Position at each later section start. Existing Start Positions near a proposed location are preserved rather than duplicated.
7. A level shorter than 7 seconds remains one section because it cannot be split while respecting the minimum.

Every generated Start Position also has **Reset Camera** enabled, so previous camera offsets, zoom, or rotation do not carry into the new section. Sections now target **7–15 seconds** instead of 7–25 seconds.

The planner logs how many natural boundaries it detected, how many short sections it merged, and how many long sections it split. This is a geometry-based heuristic: levels with unusual teleportation, trigger-driven movement, or sparse object layouts may still need manual review.

## Vertical position estimation

The Y algorithm now uses a recorded player path whenever the mod's recorder or an imported macro provides usable position samples.

1. Click **Record** and play the level to capture a path directly, or click **Load** and select a JSON macro. The importer checks common position fields such as `xpos/ypos`, `x/y`, or player-specific X/Y fields. It can read samples stored in a top-level path array (such as `positions`, `playerPositions`, or `trajectory`) or in per-input extension data.
2. When a sample contains a frame but no X coordinate, the frame is converted to editor X using the level's native timeline conversion. The macro's Y values are then interpolated at each suggested Start Position's X coordinate.
3. Interpolation is limited to nearby samples. Large gaps are not treated as a reliable path, and the importer requires at least three usable samples across a meaningful section of the level.
4. Where the macro has no usable sample coverage, the previous geometry-based fallback is used: nearby rings, pads, and orbs are preferred; supported hazard rows can indicate a corridor; portals are weaker clues; and the editor preview player's Y is the final fallback.

**Macro format limitation:** standard GDR macros normally store input events (frame, button, player, press/release). Position data is an optional bot-specific extension, not a guaranteed field in every macro. An input-only macro cannot tell this mod the exact Y coordinate of the player, so the importer reports that it has no usable Y path instead of inventing one. The built-in recorder avoids this limitation by recording player X/Y positions itself. The current importer reads JSON macros (for example `.gdr.json`); binary `.gdr` files are not supported yet.


## Limitations

- This is a first-pass heuristic, not a true simulation of player difficulty. It may miss difficult gameplay that relies on movement, timing, slopes, moving objects, trigger interactions, or unusual physics.
- Dense object placement does not always mean difficult gameplay; decoration is ignored, but some gameplay objects can still be misleading.
- The difficulty analysis uses horizontal object positions. In unusual levels with teleportation, reverse movement, or custom trigger-driven movement, the suggested locations may not line up perfectly with perceived progress.
- A macro only improves Y placement when it includes player-position samples. Most input-only macros cannot reveal the player's actual jump arc or flight path. In that case, the geometry-based fallback remains an estimate, not a simulation.
- Levels with teleportation, moving objects, or trigger-driven vertical movement may still need manual adjustment.
- Suggested positions are added directly to the level. Review them in the editor and remove or move any that are not useful.

## Build

This is a Geode C++ mod. Install the Geode SDK, set the `GEODE_SDK` environment variable, then configure and build with CMake using the standard Geode mod workflow.
