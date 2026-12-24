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
| Lights on screen [C] | 732,986 | 616,081 | 537,737 |
| Hidden second copies [C] | 437,455 | 474,381 | 453,616 |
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

**How far ahead a file may be for.** The light of a city hangs on how many of its lamps are drawn, so a file must hold the lamps wanted
for about where the camera is. A lean file made for "now" and used for 45 s of flight lost a quarter of the light over New York 9–16 km
ahead; a file with the lamps for 60 s ahead was up to 1.6 times too bright. [C] So the way a file is for is shortened until the lamps
wanted at both ends differ by no more than the old build allowed anyway (`same_look`), and the lamps are those for its middle.

The lean file is written for places around the camera (3 % of the distance) and that far ahead along the flight path. What happens when an
outside camera swings: see "When the camera moves" at the end.

**Hills.** A worker works out the skyline seen from the camera: how high the ground reaches in 1,440 directions. A piece that is behind it as a whole
is not shown, but stays loaded. When in doubt it counts as in sight. It is looked at from the camera and from where it will be in 4 s,
both 15–40 m higher than they are; a piece goes after 3 s and only with 20 m to spare, and is back at once. Ground squares without
a height hide nothing. While the camera is slow (parked, taxiing, an outside view at rest) lean files also leave out single lamps that cannot
be seen from any of five places around and above it (`HillCut`).

**One strength.** A piece holds both strengths only while the glow is changing across it. The two far files are written with what each
corner needs, so the glow follows the camera as before.

**The tree.** Pieces are split until they are about a quarter of their distance in size, 430 m at the smallest. What is seen is loaded and shown
first; what is behind the camera waits.

**Lamp data.** 12 bytes a lamp in RAM instead of 16; no value lost.

**While X-Plane loads scenery** (dataref `async_scenery_load_in_progress`) nothing is changed unless somebody would miss it, and after a call
that blocked for 20 ms or more nothing for 2 s. That these freezes come from scenery loading is likely, not proven: the log now counts them.

**Work per frame.** At most 200 new files asked for, 24 files being loaded, and X-Plane calls for 2.5 ms (4 ms while pieces on screen wait).
Tiles with nothing to do are looked at every 4th frame. With the camera still there are no calls, no files and no memory taken.

**Levels.** Ultra and High: a spot of 0.8 pixel. Medium 1.2, Low 1.6: clearly fewer lamps, still real ones on real streets.

### What each part was chosen over

| Cost | Ways compared | Chosen, and why |
|---|---|---|
| Lights that share a pixel | (a) wider gaps for all: visible; (b) grid merging: gave rows and orbs before; (c) nested levels of detail like point clouds [R]: a lamp's strength cannot change without a new file; (d) one real lamp for each 0.8 pixel | (d): 61–75 % fewer [C], difference below a quarter-pixel turn |
| Camera circle | (a) smaller circle: reloads the city; (b) only on-screen parts: tried before, lights popped in; (c) wide file as reserve | (c): nothing to wait for when the camera swings |
| Second strength | (a) a value for each instance: X-Plane's cheap lights have none [R]; (b) both only where the glow changes | (b) |
| Behind hills | (a) each lamp in the file: a new file for every climb; (b) whole pieces, by a skyline; (c) both, (a) only at rest | (c): (b) needs no files; (a) took another half off on the ground, where it lasts |
| Files in flight | (a) lean files with the lamps of both ends of the way: 1.5–1.7 times too bright; (b) lamps for now: too dark later; (c) lamps for the middle of a way as long as the look allows | (c) |
| Files written again and again | (a) cached lean files for fixed places: many more lamps or many more files; (b) written when needed on a worker, twice as fast as before | (b) |
| Lamps X-Plane also draws | (a) leave ours out; (b) keep | (b): X-Plane's look 0.45 times as bright as ours there (docs/07-far-look section 6), so without ours the city gets dimmer |

Techniques read about before choosing [R, from summaries]: nested point-cloud levels (Potree), random simplification of fine detail that keeps
area and brightness (Cook and others), horizon culling in groups (Stewart), X-Plane's OBJ8 and lights documentation.

### Special cases the old part handled, all kept

The wide file is written by the old code, so its rules stay as they are: glow by corners, haze, colours, late night, dusk groups, dissolves,
preload, far tiles, brightness changes, distance setting, day. The lean file needs its own answer for: glow change (both strengths if
it changes within the places it is for), late night (written for the state it is in; the wide file covers the switch), dusk groups and
dissolves (each lamp keeps its group), brightness and colour settings (written again), zoom and screen size (pixel size is part of it),
day (no instances).

## 4. Result

Lights on screen at rest, 1080p [C]. `look-2.0-keep` → now. Hidden second copies are 0 everywhere but at FL350.

| Place | Ultra | High |
|---|---|---|
| Shot 1 | 732,986 → 151,366 (−79 %) | 548,557 → 134,760 (−75 %) |
| Shot 2 | 616,081 → 223,487 (−64 %) | 446,303 → 198,453 (−56 %) |
| Shot 3 | 537,737 → 186,802 (−65 %) | 415,389 → 172,031 (−59 %) |
| Los Angeles, runway | 184,845 → 32,353 (−82 %) | |
| Los Angeles, cockpit | 292,250 → 125,038 (−57 %) | 163,184 → 88,120 (−46 %) |
| Passenger window | 83,124 → 36,863 (−56 %) | |
| New York 600 / 3,050 m | 204,908 → 100,705 / 404,191 → 190,465 | |
| Frankfurt 900 / 1,524 m | 166,933 → 54,001 / 257,597 → 90,604 | |
| Paris 914 / 2,300 m | 298,664 → 151,059 / 389,152 → 180,111 | |
| Germany FL350 | 117,558 → 76,110 (−35 %) | 52,573 → 48,516 (−8 %) |
| Chicago FL350 | 162,409 → 118,728 (−27 %) | |

Medium: 88,457 / 126,263 / 111,447 in the three shots (before 411,045 / 328,759 / 316,256). Low: 59,344 / 80,432 / 73,446 (277,643 / 218,389 / 216,800).

The picture [C]: total light −0.3 to −2.9 %, half of all blocks of the picture within 1.3 of 255 levels, single pixels change about as much as when the
camera turns by a quarter of a pixel (Los Angeles 5.0–6.0 levels against 4.1–4.3; elsewhere about that or less). The worst single block is 1.6–19.4 levels off.

In flight [C]: New York 600 m 246,497 → 132,804, Los Angeles 2,500 m 319,878 → 178,855, cockpit along the coast 147,746 → 55,940. In fast
swings the wide files are shown; what that costs: "When the camera moves" at the end.

**Memory** [M, whole test program, shot 1 on a second visit]: 533 â†’ 462 MB. Two loops of 380 km: 402 MB in use after the first, 407 after the second at the same
place (134 more files loaded then), 309 and 318 at the far end: nothing piles up.

**Loading** [M, stand-in, shot 1]: with saved lights the picture is complete after about 10 s in both builds; the very first time in an area after
about 14 s before and 17 s now (the ground is prepared for the hills). Lean files follow 4â€“20 s later; until then the wide files show.

**Work per frame** [M, stand-in with X-Plane's real cost for a new instance]: camera still 0.2 ms, steady flight 0.3â€“1.0 ms, swings of 1.5â€“9 km/s 4â€“6 ms on
average and 6â€“10 at worst, as before.

## 5. What was tried and dropped

- Lamps X-Plane draws itself: leaving ours out there makes the city dimmer. Not done.
- 1.5 pixels for Medium, 2.2 for Low: too much light lost. Lean files kept in the cache, or in levels that add up: see the table above.
- No wide file as reserve: fast swings would wait for files.
- Wide files that also hold the lamps for a minute ahead: too bright in flight.

## 6. Numbers in the report before that were wrong

| | Report | Counted |
|---|---|---|
| Hidden copies, three shots | 343,465 / 365,988 / 347,077 | 437,455 / 474,381 / 453,616 |
| Lights behind hills | ~176,000 / ~66,000 / ~78,000 | 201,000 / 68,000 / 89,000 |
| "The picture tool counts 26 % fewer lights" | unknown cause | its camera circle was around the camera, not the aircraft; fixed |
| 7 ms worst frame | "our own code" | mostly 48 new instances in one frame: the limit for it did not work |

## 7. Limits

- Files in steady low flight over a dense city: 60–100 a second, as before (cockpit along the coast 8–19). They are written by a worker, not in the frame.
  Fewer would need lamps chosen by X-Plane while it draws, which the public SDK cannot do for the cheap kind of light.
- Not tested: VR, Mac and Linux in the simulator. What the new build does to the frame rate in X-Plane itself is an estimate until it is flown.

## When the camera moves (after the first flight, 2026-12-23)
**What went wrong** [M, the user's log and pictures]. The first version of all this saved lights only while the camera was calm. As soon as an outside view
moved, every piece went back to its wide file: 1.1 to 1.3 million lights held on Ultra instead of 365,000 to 480,000, 20 to 25 ms more for each frame. On
Low the two files even look different (326,000 lights against 73,000 joined ones), so the city changed its look seconds after every move. The report before
that flight gave the calm numbers without saying so.

**Now**
- A lean file stays on screen while the camera moves by itself, up to 15 % of the distance beside its place or 1.5 times higher or lower, until the next
  one is there. Those furthest off are written first. In flight the strict limits stay: there a piece that keeps an old file gets up to 1.7 times too bright.
- Fast swings leave these places before a new file is loaded, so no lean file is asked for that would last less than 2 s. For them the wide file is lighter:
  lamps that share a spot from **every** place the camera may swing to are one light. High and Ultra 1.2 pixels, Medium 1.5, Low 1.8.
- With a distance set by hand its edge runs through the city and moves with the camera. What is on screen stays up to 1.2 times that distance.
- The main thread never waits for a worker: jobs are handed over, and results taken, when the list is free, else in the next frame. The user's log had frames
  of 53 to 1,030 ms in our code without one X-Plane call. A low-priority worker that holds the list while all cores are busy explains them, but that is
  not proven: such a frame now logs which part took the time and how much of it the processor worked.

| Lights on screen, view like the user's (400 m/s, 5,600 m) [C] | still | swinging | still again |
|---|---|---|---|
| Ultra, locked look | 645,596 | 545,228 to 624,603 | 545,228 |
| Ultra, first version | 287,635 | 407,683 to 480,283 | 267,521 |
| Ultra, now | 287,642 | 251,541 to 284,590 | 248,608 |
| Low (50 km), first version | 87,573 | 178,918 to 184,692 | 85,702 |
| Low (50 km), now | 87,577 | 82,345 to 85,813 | 82,634 |

Swings of 3 and 9 km/s and up and down, against the locked look: 30 to 47 % fewer on screen, held 460,000 to 860,000 instead of 750,000 to 1,250,000.
Difference of the pictures 3.8 to 4.9 levels, where a quarter of a pixel gives 3.8 to 4.5. The change when the camera stops: Low 8.7 levels before, 3.0 now
(a quarter of a pixel: 4.3); Ultra 4.0 before, 1.1 now. Guard: `flight_e` fails with the first version's rules.
Not measured yet: the time per frame of this version in X-Plane. In the user's flight even 73,000 to 92,000 lights left 35 to 72 ms of CPU, so most of that
is X-Plane and other plugins.

## Fixed lights around an outside view (after the second flight, 2026-12-23)
**What was wrong** [M, the user's log]. The camera still made the plugin work: 33,261 files written and 31,656 loaded in about 5 minutes for 700 to 1,150
pieces, and 295,000 to 415,000 lights held with a calm camera became up to 723,000 while it moved. Four causes, all of them the camera's place: a lean file
for each place it rested at, the circle around the aircraft growing in three steps, pieces split and joined by their distance to the camera, and lamps
behind hills taken away and brought back.

**Now**, with an outside view:
- One set of lights around the aircraft, made for every place within 12 km beside it and up to 14 km high. No lean files, no hill rule.
- Piece sizes and the drawing distance follow the aircraft, not the camera. Only a camera that comes closer than about 4 km to the ground and moves slower
  than 150 m/s gets the fine pieces near it.
- Pieces the camera may see from near and far hold both glow strengths; X-Plane skips the one that is hidden (about 8 ns instead of 54).
- New files: when the aircraft has flown on (a fifth of the circle), when the camera is more than 18 km beside it, higher than before in this look
  outside (farther tiles), or zoomed in by more than 1.6 times. The cockpit keeps its lean files; it gets them back 3 minutes after the last look from outside.
- Lamps closer together than this many pixels from everywhere in the circle are one light: High and Ultra 2.4, Medium 2.8, Low 3.4.

| Los Angeles from 5,600 m, camera swinging at 400 to 5,000 m/s, 1.5 to 14 km high [C] | before | now |
|---|---|---|
| High: files loaded in 19 s of swings | 2,500 | 81 (far tiles, once), then 0 |
| High: lights held | 454,972 to 630,715 | 425,012 to 425,245 |
| High: lights on screen, calm | 246,141 | 244,142 |
| Low, 50 km: lights held | 145,974 to 212,916 | 236,233, always |
| Low, 50 km: lights on screen, calm | 87,577 | 139,357 |
| Ultra: lights on screen, calm (locked look 645,596) | 287,642 | 278,022 |
| High: aircraft flying at 200 m/s, seen from outside: files a second | 126 | 68 |
| High: memory of the test program after the swings | 780 MB | 319 MB |

What it costs: a calm outside view on Low has more lights than before, because nothing is made for its place alone. The pictures against the locked look:
total light -3.3 to -0.7 % on High and Ultra, single pixels 7.0 to 8.4 levels where a quarter of a pixel gives 3.9 to 4.3. At 4 x zoom Ultra and High have
slightly grainier streets far away, Medium and Low clearly so (Low: far motorways are dotted). Guard: `flight_e` fails if a swing writes a file or changes
the lights held by 1 %.

Measured in the user's flight before this change [M]: LumenGrid off 32 to 37 ms of CPU; on, with 302,000 lights and a calm camera, 48 to 51 ms, of which the
plugin itself 0.3 ms. The time per frame with fixed lights is not measured in X-Plane yet.

### After the third flight (2026-12-23, 19:03)
**Measured in X-Plane** [M]: once the city had settled, 327,295 lights held all the time while the camera swung, files written went to 0. Main thread 38 to 51 ms in
most steady views (one 56 ms), the plugin itself 0.3 to 0.7 ms.

**One flaw** [M]: a camera more than 18 km from the aircraft took the fixed area along every few seconds, and the small pieces of the areas it had left stayed
for 60 s: 4,879 pieces instead of 1,602, 52 to 72 ms, and one freeze of 576 ms inside X-Plane while they went. Now the area waits until the camera is slower
than 150 m/s (or up to 54 km away), and only pieces split for a close camera stay 60 s, the others 8 s.

| High, camera 32 km out and back [C] | before | now |
|---|---|---|
| Pieces, at the end | 3,652 | 1,465 |
| Lights held | 701,867 | 425,248 |
| Files loaded a second on the way back | 160 | 0 |

Other cities, High, 5,000 m, against the locked look [C]: Paris 238,536 lights on screen instead of 368,862, Chicago 187,841 instead of 317,626; total light
-1.2 and -0.7 %. The same swing a second time loads nothing over Chicago, 1 file a second over New York and 10 over Paris, where far areas were still
loading for the first time.

Tried and dropped: fewer hidden copies (1 to 3 % fewer, not worth a wrong glow). Guard: `flight_g`.

### The white band at the horizon (2026-12-23, evening)
**What was wrong** [C, from the user's picture at 407 m in the cockpit]. The lights for all around an outside view were kept for 3 minutes after going back into
the cockpit, and even the files made for the cockpit had the lamps wanted from the other places, up to 14 km high. Seen flat, those extra streets pile up: twice the
lamps between 10 and 40 km. **Now** a camera that is back at the aircraft (within 400 m for 1.5 s) gets files for its own place alone. The far files for outside
stay loaded, so going out again writes none of them.

| Cockpit, High, against the locked look [C] | before | now |
|---|---|---|
| 440 m, just after an outside view: light, 95 % of blocks up to | +11 %, +40 levels | -0.8 %, 0 |
| the same: lights on screen (locked 122,268) | 138,971 | 64,460 |
| 1,500 m: light, lights on screen | +3.9 %, 133,727 | -8.1 %, 89,723 |
| 4,000 m | +6.3 %, 148,419 | -3.4 %, 116,390 |
| 10,000 m | +13.6 %, 135,032 | -0.5 %, 99,448 |

The change takes between 5 and 17 s after going back in. Not changed: an outside camera that is low and more than 400 m from the aircraft has the band of the locked look.
Guard: `flight_e` fails if a cockpit file has lamps for other places.
