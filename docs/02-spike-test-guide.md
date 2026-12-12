# Spike test guide: streaming to the horizon (version 0.13.0)

## What changed
- **Lamps everywhere, not just a 30 km circle around LA.** The plugin loads the street lamps of every
  1×1 degree area around you, nearest first, out to the horizon. The higher you fly, the further the
  horizon, so the further it loads (50 km on the ground, about 400 km at 11,000 m, at most 500 km).
- **Works like a city in a game.** Close up you get every lamp. Further away, lamps that would sit on the
  same pixel are joined into one brighter light, with the same total light (mode G's look). Each area has
  three detail levels: the whole area, 1/8-degree blocks, and 2 km pieces. It only switches level once
  the new pieces are loaded, so nothing goes dark while loading.
- **Turning the camera never makes lights pop in.** Everything around you stays loaded. X-Plane itself
  skips what is off screen.
- **Areas far behind you are unloaded,** and their files are deleted.
- **X-Plane keeps its own lamps up close** (with their road light and glow). LumenGrid takes over where they fade, about 750 m out, stretched by your LOD setting. The hiding pack from 0.12.0 is removed.
- **The whole world:** X-Plane's compressed Global Scenery is now read too, so every city gets lamps.
- **Ground height for far areas** is read from the scenery's terrain mesh. Close areas still use
  X-Plane's terrain probe.

## How to test
1. Start X-Plane and load a flight anywhere. LA is best: Plugins → LumenGrid Spike → Go to view.
2. **The first time** X-Plane sees the new scenery pack, it adds it to `scenery_packs.ini`. The log
   says where it went. It needs to be above simHeaven's library, which is normal for a new pack.
3. Give it about a minute to load around you. The log prints a status line every 10 seconds with how
   many areas are ready.
4. Look around and fly around. Things to check:
   - Lamps reach the horizon.
   - There are no doubled lamps (ours plus X-Plane's).
   - Nothing pops in when you turn the camera.
   - There are no dark holes while it loads.
5. **Benchmark:** Plugins → LumenGrid Spike → Run benchmark (75 s, hands off). It runs 3 rounds of
   OFF then ON.

## What the log shows
- `stream: tile +34-118 ready: N lamps, ... read X ms + build Y ms ...`: one area finished loading.
- `stream: ON,... | radius R km | tiles ... | lamp data in RAM M MB | L lights held ...`: the status line,
  every 10 seconds.
- `stream: SUMMARY,ON,delta_p50=...`: the benchmark result. The cost is lamps ON minus OFF, in
  milliseconds of main-thread CPU per frame.
