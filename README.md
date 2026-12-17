# StartPos Practice

A Geode mod for Geometry Dash that automatically creates a useful set of Start Positions when a level is opened in the editor.

## What it does

The mod creates two kinds of practice positions:

- **Coverage positions:** at 25%, 50%, and 75% progress, so the practice copy covers the whole level.
- **Difficulty positions:** extra Start Positions shortly before sections that look challenging based on their gameplay objects.

Existing Start Positions are preserved. The mod checks for an existing Start Position near each suggestion before creating another one, so reopening the editor does not keep adding duplicates.

## Progress calculation

For levels with a saved 2.2+ verification time, the mod converts 25%, 50%, and 75% of the saved time into X positions using Geometry Dash's native `LevelEditorLayer::posForTime()` function. The timestamp is stored in 240 Hz ticks.

For unverified / legacy levels, it uses the game's calculated spatial level length (`m_levelLength`). If that value is not initialized, it falls back to the rightmost object plus an end-wall padding estimate.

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
- The current implementation keeps the editor player's Y coordinate for each generated Start Position.
- Suggested positions are added directly to the level. Review them in the editor and remove or move any that are not useful.

## Build

This is a Geode C++ mod. Install the Geode SDK, set the `GEODE_SDK` environment variable, then configure and build with CMake using the standard Geode mod workflow.
