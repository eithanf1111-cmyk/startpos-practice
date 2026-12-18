# StartPos Practice

A Geode mod for Geometry Dash that records player paths from the pause menu, imports saved macros, and generates practice Start Positions.

## What it does

The mod creates two kinds of practice positions when you click **Place SPs** in the editor:

- **Coverage positions:** at 25%, 50%, and 75% progress, so the practice copy covers the whole level.
- **Difficulty positions:** extra Start Positions shortly before sections that look challenging based on their gameplay objects.

Generation is manual: opening a level does not change it. The editor has **Load** and **Place** controls arranged horizontally to the left of the right-hand tool column. Load opens a file picker for a JSON macro; Place generates the positions. Recording is controlled from the playtest pause menu, so it no longer takes up space beside the editor tools. Existing Start Positions are preserved, and the mod checks for an existing Start Position near each suggestion before creating another one.

## Recording a player path

1. Start a playtest of the level.
2. Pause the playtest and click **Record** in the pause menu.
3. Resume playing. The mod samples the player's actual X/Y position as the game updates.
4. Pause again and click **Stop Rec** to finish and save. Leaving the playtest or completing the level also saves automatically.
5. The mod writes `recorded-player-path.json` inside the `macros` folder in its Geode mod save directory. Short recordings are saved too; the file is only useful for placement where it has enough distinct X positions. The pause menu shows the exact saved file path. If a write fails, recording remains active so you can retry **Stop Rec**. The path is also loaded into the current editor session, so after returning to the editor you can click **Place** immediately. You can also use **Load** to import the saved JSON later.

The recording controls are available from the pause menu: **Record** starts a new path and **Stop Rec** saves it. The recording stores the player's position path, not button presses. It is designed to provide the Y coordinates needed for Start Position placement. The path is associated with the level ID and name so it is not applied to a different level by accident.


## Importing ToastyReplay GDR JSON paths

StartPos Practice can read ToastyReplay GDR JSON files when they contain CBS playback anchors. Those anchors store player 1's X/Y state.

1. In ToastyReplay, set **Input Accuracy** to **CBS** before recording.
2. In the recording-format selector, choose **GDR JSON** (not TTR3 and not binary GDR).
3. Record the level and save the macro.
4. In the editor, click **Load** and select the resulting `.gdr.json` file.

**Important:** ToastyReplay only writes these position anchors for non-Vanilla accuracy modes such as CBS. A Vanilla GDR JSON file contains inputs but may not contain a player path, so it will not help this importer. StartPos Practice reads the anchor positions; it does not replay the macro.

The current ToastyReplay release metadata lists Geometry Dash 2.2081 and Geode 5.8.1. This project targets Geometry Dash 2.2091 and Geode 6.1.0, so ToastyReplay compatibility with that newer game build is not confirmed. Its repository is archived, and you should not assume it will install or work on every setup. See the [ToastyReplay repository](https://github.com/ToastexGD/ToastyReplay) and [GDR extension format documentation](https://github.com/GMDPLUTONIC/DGReplayFormat).

Other recorders that only save button press/release events (for example, `.gdm` input macros) do not contain the positions StartPos Practice needs.

## Progress calculation

For levels with a saved 2.2+ verification time, the mod converts 25%, 50%, and 75% of the saved time into positions using Geometry Dash's native `LevelEditorLayer::posForTime()` function. The timestamp is stored in 240 Hz ticks.

For unverified / legacy levels, it uses the game's calculated spatial level length (`m_levelLength`). If that value is not initialized, it falls back to the rightmost object plus an end-wall padding estimate.

## Vertical position estimation

The Y algorithm now uses a recorded player path whenever the mod's recorder or an imported macro provides usable position samples.

1. Click **Record** and play the level to capture a path directly, or click **Load** and select a JSON macro. The importer checks common position fields such as `xpos/ypos`, `x/y`, or player-specific X/Y fields. It can read samples stored in a top-level path array (such as `positions`, `playerPositions`, or `trajectory`) or in per-input extension data.
2. When a sample contains a frame but no X coordinate, the frame is converted to editor X using the level's native timeline conversion. The macro's Y values are then interpolated at each suggested Start Position's X coordinate.
3. Interpolation is limited to nearby samples. Large gaps are not treated as a reliable path, and the importer requires at least three usable samples across a meaningful section of the level.
4. Where the macro has no usable sample coverage, the previous geometry-based fallback is used: nearby rings, pads, and orbs are preferred; supported hazard rows can indicate a corridor; portals are weaker clues; and the editor preview player's Y is the final fallback.

**Macro format limitation:** standard GDR macros normally store input events (frame, button, player, press/release). Position data is an optional bot-specific extension, not a guaranteed field in every macro. An input-only macro cannot tell this mod the exact Y coordinate of the player, so the importer reports that it has no usable Y path instead of inventing one. The built-in recorder avoids this limitation by recording player X/Y positions itself. The current importer reads JSON macros (for example `.gdr.json`); binary `.gdr` files are not supported yet.

## Difficulty-analysis algorithm

The first version uses a geometry-based heuristic. It does not claim to know the exact difficulty of a section; it identifies likely demanding areas from object layout.

1. Collect hazards, interactive objects (rings and pads), and gameplay-transition portals. Ordinary decoration and solid blocks are ignored so visual clutter does not automatically count as difficulty.
2. Sort those objects by horizontal position.
3. Scan the level using overlapping 600-unit windows, advancing 300 units at a time.
4. Give each window a score from:
   - hazard density (45%)
   - closely spaced hazards, within 110 units (25%)
   - interactive objects (15%)
   - gameplay-transition portals (15%)
5. Keep local score peaks above a minimum threshold. This prevents every overlapping window from becoming a separate suggestion.
6. Place each difficulty Start Position 150 units before the first hazard in its window, giving the player a short lead-in.
7. Prefer the highest-scoring sections first, enforce at least 700 units between difficulty suggestions, and cap the number of extra difficulty positions at eight.

The 25%, 50%, and 75% coverage positions are always considered independently of the difficulty suggestions.

## Limitations

- This is a first-pass heuristic, not a true simulation of player difficulty. It may miss difficult gameplay that relies on movement, timing, slopes, moving objects, trigger interactions, or unusual physics.
- Dense object placement does not always mean difficult gameplay; decoration is ignored, but some gameplay objects can still be misleading.
- The difficulty analysis uses horizontal object positions. In unusual levels with teleportation, reverse movement, or custom trigger-driven movement, the suggested locations may not line up perfectly with perceived progress.
- A macro only improves Y placement when it includes player-position samples. Most input-only macros cannot reveal the player's actual jump arc or flight path. In that case, the geometry-based fallback remains an estimate, not a simulation.
- Levels with teleportation, moving objects, or trigger-driven vertical movement may still need manual adjustment.
- Suggested positions are added directly to the level. Review them in the editor and remove or move any that are not useful.

## Build

This is a Geode C++ mod. Install the Geode SDK, set the `GEODE_SDK` environment variable, then configure and build with CMake using the standard Geode mod workflow.
