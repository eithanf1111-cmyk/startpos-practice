# StartPos Practice

A small Geode mod for Geometry Dash. When a level is opened in the editor, it adds a real Start Position at the point that corresponds to 50% progress.

## How the 50% position is calculated

Geometry Dash has two percentage systems:

- **Unverified / legacy levels:** percentage is based on horizontal position. The mod uses half of the game's calculated level length (m_levelLength), which includes the end-wall space after the final object.
- **Levels with a saved 2.2+ verification time:** percentage is based on elapsed level time. The saved GJGameLevel::m_timestamp is stored in 240 Hz ticks, so the mod calculates the halfway time as m_timestamp / 480 seconds.

For verified-time levels, the mod calls Geometry Dash's own LevelEditorLayer::posForTime conversion to turn that time into an X coordinate. This is preferable to manually estimating movement: the game's editor timeline is built around its speed/time mapping, so speed portals and TimeWarp are handled by the same native conversion used by the game.

If the saved verification time is stale because the level was edited after its last successful verification, the Start Position follows the percentage mapping the game currently uses (which may also be stale until the level is verified again).

## Current behavior

- Uses Geometry Dash's Start Position object (object ID 31).
- Automatically places the Start Position when the editor opens.
- Uses the game's saved verification time and native time-to-position conversion when available.
- Falls back to half of the game's calculated spatial level length for unverified / legacy levels.
- Keeps the editor player's current Y coordinate.
- If it finds a Start Position at the previous version's old estimated midpoint, it moves that one to the new calculated location rather than leaving the outdated position behind.
- Does not overwrite unrelated Start Positions elsewhere in the level.

**Limitations:** unusual gameplay involving reverse movement, teleportation, or custom trigger-driven movement can make a single time-to-position conversion less representative of the actual route. Platformer levels are not the primary target of this first implementation.

## Build

This is a Geode C++ mod. Install the Geode SDK, set the GEODE_SDK environment variable, then configure and build with CMake using the standard Geode mod workflow.

## Future: automatic practice-position algorithm

The planned algorithm should choose useful *section beginnings*, not simply divide every level into equal chunks.

1. **Read the level geometry.** Parse objects and sort them by X coordinate. Identify hazards, gaps, moving objects, portals, speed changes, mode changes, gravity changes, and other gameplay transitions.
2. **Divide the level into short analysis windows.** For each window, calculate features such as hazard density, nearby object spacing, number of transitions, timing precision demands, and how abruptly the difficulty changes.
3. **Calculate a difficulty score.** Combine normalized feature values into a score. For example, a dense sequence of closely spaced hazards after a speed portal should score higher than a long empty corridor.
4. **Find difficult sections.** Smooth the scores across neighboring windows, then find local peaks. Merge peaks that are very close so the mod does not create many nearly identical Start Positions.
5. **Place the Start Position before the challenge.** Move each candidate slightly earlier than the detected difficulty peak. This gives the player enough lead-in to learn the approach, rather than spawning them directly inside the hard part.
6. **Choose a useful number of positions.** Rank candidates by score, keep the strongest ones, and enforce a minimum distance between them. Always keep the 50% position as a baseline in the initial version.
7. **Improve with play data.** Optionally let the player record attempts. Repeated deaths or resets around the same section can increase that section's priority; consistent clears can lower it.

### Candidate scoring (conceptual)

For each window i:

    score[i] =
        0.30 * hazard_density[i]
      + 0.20 * precision_demand[i]
      + 0.20 * transition_count[i]
      + 0.15 * movement_complexity[i]
      + 0.15 * recent_failure_rate[i]

Each input is normalized to the range 0–1. The weights are starting values for testing, not proven constants. If no attempt data is available, redistribute the failure-rate weight across the geometry-based features.

The final system should let players preview, move, and remove suggested positions before saving them. Geometry alone cannot perfectly measure difficulty, so player feedback and actual attempt results should refine the suggestions.
