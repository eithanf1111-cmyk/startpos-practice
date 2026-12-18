# StartPos Practice

A Geode mod for Geometry Dash that adds a button to the editor to generate a useful set of Start Positions on demand.

## What it does

The mod creates two kinds of practice positions when you click **Place SPs** in the editor:

- **Coverage positions:** at 25%, 50%, and 75% progress, so the practice copy covers the whole level.
- **Difficulty positions:** extra Start Positions shortly before sections that look challenging based on their gameplay objects.

Generation is manual: opening a level does not change it. Existing Start Positions are preserved, and the mod checks for an existing Start Position near each suggestion before creating another one.

## Progress calculation

For levels with a saved 2.2+ verification time, the mod converts 25%, 50%, and 75% of the saved time into positions using Geometry Dash's native `LevelEditorLayer::posForTime()` function. The timestamp is stored in 240 Hz ticks.

For unverified / legacy levels, it uses the game's calculated spatial level length (`m_levelLength`). If that value is not initialized, it falls back to the rightmost object plus an end-wall padding estimate.

## Vertical position estimation

Every generated Start Position receives an estimated **X and Y**. The mod does not copy one fixed Y value to every position.

1. The game's timeline conversion is used only to find the X coordinate for verified-level coverage positions. Its Y value is not treated as the player's Y, because it is not a simulation of the player's movement or inputs.
2. The mod first looks for rings, pads, and orbs within 360 editor units of the target X (including gravity and spider variants). These are the strongest clues to where the player is expected to travel. The closest marker is preferred, with nearby markers at a similar height blended together.
3. If there is no nearby route marker, it examines hazard positions within 540 editor units. It only infers a playable corridor when it finds two separated vertical hazard rows, each supported by multiple objects, with similar strength; it then uses the midpoint between them. A single row of spikes is not enough evidence to identify the player's lane.
4. Nearby portals are used as a weaker clue when route markers and a two-row hazard corridor are unavailable. If there still is not enough evidence, it falls back to the editor preview player's Y instead of making an unsupported guess.

The generated positions log both X and Y in the Geode console to make testing easier.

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
- Y is an estimate, not a replay of the player's actual inputs. The mod cannot know the exact jump arc or chosen flight path in ship, wave, or platformer gameplay from object placement alone. In those cases, the nearby object layout is only a best-effort guide.
- Levels with teleportation, moving objects, or trigger-driven vertical movement may still need manual adjustment.
- Suggested positions are added directly to the level. Review them in the editor and remove or move any that are not useful.

## Build

This is a Geode C++ mod. Install the Geode SDK, set the `GEODE_SDK` environment variable, then configure and build with CMake using the standard Geode mod workflow.
