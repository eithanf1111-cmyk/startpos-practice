# StartPos Practice

A small Geode mod for Geometry Dash. Its first version has one job: when a level is opened in the editor, it adds a real Start Position object at an estimated 50% point.

## Current behavior

- Uses Geometry Dash's Start Position object (object ID 31).
- Estimates the level's horizontal extent from the rightmost non-Start-Position object.
- Places the Start Position at half of that X coordinate.
- Uses the editor player's current Y coordinate.
- Does not add a second Start Position if the level already contains one.

**Important:** this first version estimates the level end from object positions. It does not yet calculate the game's exact percentage mapping, and it has not been compiled or tested in-game in this environment. Long objects extending beyond their origin, empty sections after the last object, and unusual layouts can make the estimate differ from the displayed 50%.

## Build

This is a Geode C++ mod. Install the Geode SDK, set the `GEODE_SDK` environment variable, then configure and build with CMake using the standard Geode mod workflow.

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

For each window `i`:

```text
score[i] =
    0.30 * hazard_density[i]
  + 0.20 * precision_demand[i]
  + 0.20 * transition_count[i]
  + 0.15 * movement_complexity[i]
  + 0.15 * recent_failure_rate[i]
```

Each input is normalized to the range 0–1. The weights are starting values for testing, not proven constants. If no attempt data is available, redistribute the failure-rate weight across the geometry-based features.

The final system should let players preview, move, and remove suggested positions before saving them. Geometry alone cannot perfectly measure difficulty, so player feedback and actual attempt results should refine the suggestions.
