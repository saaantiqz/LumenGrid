# 07 – Same picture, fewer lights

2026-12-23, branch `optimize-2.0`, from tag `look-2.0-keep`. The look of that tag is locked. Each number says how it was found:
**[C]** counted with the plugin itself, **[M]** measured, **[R]** researched, **[E]** estimated.

## 1. How it is counted and compared

- `tests/look_tool` runs the whole plugin in a stand-in for X-Plane and takes every light from the object files it loads. So it counts
  what X-Plane would draw, for any version of the plugin. [C]
- `tests/look_cmp` paints two builds for the same camera and measures the difference. Lights behind X-Plane's own ground mesh are left out.
- The brightness model was checked against the three real screenshots: streets, dark areas and brightness fit (correlation 0.8–0.9 for
  blocks of 4 × 4 pixels). [M]
- Yardstick: how much the picture changes when the camera turns by **a quarter of a pixel**. That happens all the time in flight.

## 2. What was wrong with the old design

| | Shot 1 | Shot 2 | Shot 3 |
|---|---|---|---|
| Lights on screen [C] | 737,358 | 616,080 | 537,744 |
| Light spots a 1080p screen can show apart (0.8 pixel) [C] | about 185,000 | about 243,000 | about 211,000 |

1. **One file had to do for every camera place.** Each piece of the city was written for a circle of up to 15 km around the aircraft, and
   all of it was on screen all the time. Seen from above, streets need many lamps; seen flat from the side the same lamps fall on the
   same pixels.
2. **Both strengths everywhere.** Lamps change their strength where X-Plane's light on the ground ends (0.87–1.13 times about 14 km). But every
   piece between 0.45 and 1.9 times that distance held each lamp twice.
3. **No idea what is behind a hill.** On the runway in Los Angeles 86 % of the lights on screen cannot be seen. [C]

These come from the design, not from slow code, so patching would not do.

## 3. The new design

Every far piece has two files:

- **The wide file** is the old one, unchanged. It is loaded and ready but normally not shown.
- **The lean file** has only what the camera needs now: the lamps of the wide file, in the strength they have there now. A lamp closer than
  0.8 pixel to a more important one gives its light to that one. Real lamps, real places; no grid, nothing moves.

The lean file is good for places around the camera (3 % of the distance) and ahead along the flight path. When the camera leaves them,
zooms in or swings around, the piece shows its wide file at once, and gets a new lean file when the camera is calm. So a fast swing looks
like before.

**Hills.** A worker works out the skyline seen from the camera: how high the ground reaches in 1,440 directions. A piece that is behind it as a whole
is not shown, but stays loaded. When in doubt it counts as in sight.

### What each part was chosen over

| Cost | Ways compared | Chosen, and why |
|---|---|---|
| Lights that share a pixel | (a) wider gaps for all: visible; (b) grid merging: gave rows and orbs before; (c) nested levels of detail like point clouds [R]: a lamp's strength cannot change without a new file; (d) one real lamp for each 0.8 pixel | (d): 61–75 % fewer [C], difference below a quarter-pixel turn |
| Camera circle | (a) smaller circle: reloads the city; (b) only on-screen parts: tried before, lights popped in; (c) wide file as reserve | (c): nothing to wait for when the camera swings |
| Second strength | (a) a value for each instance: X-Plane's cheap lights have none [R]; (b) both only where the glow changes | (b) |
| Behind hills | (a) each lamp in the file: a new file for every climb; (b) whole pieces, by a skyline | (b): needs no files |
| Lamps X-Plane also draws | (a) leave ours out; (b) keep | (b): X-Plane's look 0.45 times as bright as ours there (docs/07-far-look section 6), so without ours the city gets dimmer |

Techniques read about before choosing [R, from summaries]: nested point-cloud levels (Potree), random simplification of fine detail that keeps
area and brightness (Cook and others), horizon culling in groups (Stewart), X-Plane's OBJ8 and lights documentation.

### Special cases the old part handled, all kept

The wide file is written by the old code, so its rules stay as they are: glow by corners, haze, colours, late night, dusk groups, dissolves,
preload, far tiles, brightness changes, distance setting, day. The lean file needs its own answer for: glow change (both strengths if
it changes within the places it is for), late night (written for the state it is in; the wide file covers the switch), dusk groups and
dissolves (each lamp keeps its group), brightness and colour settings (written again), zoom and screen size (pixel size is part of it),
day (no instances).
