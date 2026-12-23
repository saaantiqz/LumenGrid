# 07 – The far look: every light is a real lamp

2026-12-23, branch `far-lights`. Follows docs/06 (what was wrong). Code: `src/spike/far_look.*`.
Not checked in X-Plane yet; everything below is from the picture tool and from simulations.

## 1. Why one band looked like a city and the rest did not

Numbers from the preview picture of view F (LA from 2,290 m), by distance:

| Zone | km | lights per km² | side / main / motorway | side-street lamps shown | gap between lamps across the view |
|---|---|---|---|---|---|
| in front | 9–12 | 604 | 96 / 0 / 4 % | 100 % | 9.6 px |
| just in front | 12–15 | 461 | 98 / 0 / 2 % | 100 % | 7.5 px |
| **the circled band** | 16–21 | 558 | 99 / 0 / 1 % | 100 % | 5.4 px |
| just behind | 21–26 | 138 | 12 / 75 / 12 % | 2.6 % | 163 px |
| further behind | 26–40 | 49 | 20 / 67 / 13 % | 2.2 % | 138 px |

- In the band **every lamp of every street** was drawn, 5 px apart, so a street reads as a line.
- Behind it only 1 in 40 side-street lamps was left, 140–160 px apart: that is noise, not a street.
- In front the lamps were as complete, but further apart on screen, so the lines looked broken up.
- The stripe's extra brightness came from the picture tool (X-Plane's lamps did not fade towards 21 km, no haze, light
  background). It was measured again on four real screenshots and fixed (`d79589a`).

## 2. What is drawn now

Every light is a real lamp at its real place. Nothing is merged, moved or invented. Two rules, both from how things look
from the camera (never from where the camera points, so turning and zooming change nothing):

1. **Along a street** every 2nd, 4th, 8th… lamp stays, so that neighbours look about the same distance apart.
2. **Whole streets** go when they look too close to the next one: side streets first, then main roads, then motorways.

A lamp fades before it goes. Lamps that stay carry part of the light of those left out. Streets are put together from
road pieces and ranked in `src/lamps/streets.*`.

| Quality | gap between lamps | streets kept apart by |
|---|---|---|
| Low | 1.8 mrad | 3.0 gaps |
| Medium | 1.3 | 2.8 |
| High (default) | 1.0 (about 1 px at 60° and 1080p) | 2.5 |
| Ultra | 0.8 | 1.8 |

## 3. Brightness and colour by distance

Share of the light of a picture with *every* lamp drawn (that takes the shape of the city out of the numbers), High:

| km | LA (F) | Paris |
|---|---|---|
| 16–17 | 0.60 | 0.63 |
| 18–19 | 0.58 | 0.58 |
| 20–21 | 0.54 | 0.38 |
| 22–23 | 0.57 | 0.37 |
| 24–26 | 0.45 | 0.29 |
| 30–33 | 0.49 | 0.44 |
| 36–40 | 0.32 | 0.24 |

In mean brightness Paris goes 73 → 67 → 58 → 51 → 57 → 55 → 58 from 18 to 26 km. Before the last fix it halved there (62 → 30).

Orange light in Paris used to jump from about 10 % to 50 % between 20 and 30 km: past X-Plane's edge the (orange) main roads
carry 70–80 % of the light instead of 10–20 %. Now they take on 30 % of the colour of the side streets they stand for, and
the regional tint grows slowly from 8 to 80 km.

## 4. Cost

Lights in view / held, High, picture tool:

| View | 1.2 | new | in view |
|---|---|---|---|
| F, LA 2,290 m | 126,947 / 355,527 | 132,272 / 422,140 | +4 % |
| E, LA 2,667 m | 69,662 / 243,096 | 77,765 / 290,867 | +12 % |
| D, 4,600 m | 103,747 / 201,042 | 130,413 / 240,445 | +26 % |
| Chicago, FL350 | 50,400 / 199,422 | 68,565 / 269,026 | +36 % |
| Paris, 2,300 m | 93,410 / 288,068 | 121,532 / 395,138 | +30 % |
| New York, 600 m | 160,705 / 567,924 | 120,273 / 530,438 | −25 % |
| Frankfurt, 700 m | 77,798 / 321,263 | 56,883 / 271,012 | −27 % |

X-Plane needs about 30–40 ns per light in view, so the difference is **+0.2 to +1.1 ms** per frame, or **−0.7 to −1.6 ms** on
the two low views. This is an estimate; `lumengrid/benchmark` gives the real figure.

Files written again as the view moves (simulated flights): 22–37 pieces per second, plus 6–31 new ones, 1.1–1.8 MB/s. 1.2
swapped 15–185 whole squares per second. Files that were replaced are deleted, so a long flight does not fill the disk.
RAM: each lamp is kept about 1.5 times (5.6 times without sharing between the levels).

## 5. No visible swaps

A new file and the one it replaces share the same four lamp groups. For 1.6 s the new one takes over one group after the
other, in the same frame the old one gives it up. Each lamp is shown exactly once at every step (tested). It is skipped at
dusk while lamps are still coming on, and with "Fade near the ground" on.

## 6. Where the values come from

| Value | From |
|---|---|
| Side street : main road : motorway = 1 : 2.2 : 5 | real lamp output, docs/05 section 3. Reached by 40 km; close by X-Plane's 1 : 1.3 : 1.9 stays, or lamps would jump where ours take over |
| Lamp strength and colour close by | read from X-Plane's `lights.txt` at start |
| Regional colours, late-night switch-off | docs/05 sections 4 and later |
| Where lamps stand | the installed road network and X-Plane's lamp rules |
| X-Plane's lamps end at ~21 km (from 2,300 m) and look 0.45 × as bright as ours; haze by distance | measured on screenshots F, F-off, E and D |
| Side-street colour (0.95 0.87 0.80) | mean of X-Plane's side-street lamps around LA and Paris |

**No real figure found, chosen by looking at pictures:** the gaps in the table of section 2; how much light a lamp carries for
those left out (power 0.5, 0.75 at the horizon); the 30 % colour share; the 25 % regional tint; taking back 60 % of the haze's
reddening. **Kept from 1.2, also without a source:** traffic 70 %, houses 70 % (testers found 100 % too much), junction
masts 3.5 ×.

## 7. Tried and dropped

- Wider lamp gaps with more streets: read as rows of dots. Fewer but solid streets look better at the same cost.
- Half of the regional colour by 30 km, or 60 % of the side streets' colour: too orange, or too even.
- Thinning later under X-Plane's lamps: a brighter band before 21 km.

## 8. Not known without the sim

- Real frame times, and whether a swap is noticeable while flying.
- How X-Plane decides where its own lamps, and their light on the ground, end at other heights and settings. Section 9
  has what two flights showed; the glow is set for that.

Pictures: `07-pictures/` (before, preview and new; same view, size and haze).

## 9. The glow line and the dark lines (2026-12-23)

Two things seen in the sim with the first 2.0 build, from three screenshots over Los Angeles. The cameras were worked out
from the lamps (heights 11,470 m, 8,247 m and 1,514 m; the log says 11,292, 8,228 and 1,526).

**Glow line.** Looking down on the city, streets were bright near the camera and dim past a curved line.

- The line is a circle: the extra light fades from about 12 km and is gone at 14.4–15 km from the camera, in both high views.
- It is not the edge of our pieces (mapped on the ground: the pieces are squares, the line is not).
- Only side streets change, main roads and motorways hardly do.
- It is stronger the steeper one looks: side streets 3.6 x our own light at 64°, 2.4 x at 43°, little at 5,000 ft.
- That fits the light X-Plane's lamps throw **on the ground**, which ends closer than the lamps themselves (21 km, docs/06).
  It is concluded from these measurements, not from X-Plane's documentation.

The first answer (one fixed glow from 12 to 15 km, written into the files) failed in the sim: see section 10.

At 5,000 ft a side street lost two thirds of its light between 3 and 7 km. Up to 1.5 x the light from 8.5 km on makes up for
part of it.

**Dark lines.** Long straight dark lines ran through the far streets at 5,000 ft. They lie exactly on X-Plane's power lines
(simHeaven's "aerials" and the road overlays): it draws their wires at least a pixel thick out to 20 km, and they cover the
lights behind them. Our own rule leaves no such gaps: with every lamp drawn the picture tool showed none.

Lights 5–24 km away were then drawn a little nearer the camera, in front of the wires. That failed in the sim and is gone:
see section 12. The dark lines are X-Plane's own wires and can be seen again.

## 10. Lights that jump, tiles that lose and gain glow (2026-12-23)

Seen in the sim with that first answer, with an outside camera moving fast and a wider view (four screenshots). The checks
before it had only flown straight on, with one field of view. `tests/test_flight.cpp` now flies the whole plugin in real
time in a stand-in for X-Plane, over a made-up town (a ctest) or over Los Angeles from a real installation, and compares
every frame with where each piece should be and how bright. It shows the same faults in that build:

| Los Angeles, share of lights | first build | now |
|---|---|---|
| over half a pixel out of place, camera at 9 km/s, worst frame | 29 %, up to 10 px | 0, up to 0.13 px |
| the same, 1,500 m up at 2 km/s | 18 %, up to 39 px | 0, up to 0.16 px |
| glow wrong by over 1.35 x, camera at 3 / 9 km/s, average | 10 % / 19 % | 0 % / 1 % |
| the same, up and down between 4 and 13 km | 17 % | 10 % |
| the same, 1,500 m up at 2 km/s | 53 % | 9 % |

(The first build was flown at 30 frames per second, the new one at 20, which is harder. Right after a jump of the camera by
kilometres it takes 2-4 s until all is right again; that is not in the table.)

**Jumping.** Lights drawn in front of the wires have to follow the camera. Only 40 pieces a frame did, none of those fading.
Now all of them do in the same frame (`tick_follow`), about 1 us each.

**Where the line is.** In a picture with a view 83 degrees wide the ground light is half gone at 12.35 km, against 14.0 and
13.5 km at 72 and 73 degrees. `ground_light_mid()` goes with the square root of the zoom: a fit to three pictures, not a
rule from X-Plane.

**How strong.** Lamps made 7 x stronger came out 1.7 x brighter than the usual power of 0.55 says, so there was a dim ring
and then streets that were too bright. `cd_for()` uses what was measured. Light per lamp in the picture tool, near side = 1:

| km (83 degrees, 7,650 m) | sim, first build | no glow | now |
|---|---|---|---|
| 10 | 1.06 | 0.96 | 0.96 |
| 12 | 0.71 | 0.72 | 0.96 |
| 13 | 0.84 | 0.47 | 0.87 |
| 14.5 | 1.64 | 0.42 | 0.82 |
| 18 | 1.26 | 0.41 | 0.70 |

**Glow that follows the camera.** Files cannot be written as fast as an outside camera moves. Pieces near the line hold each
street lamp in two strengths, one of them hidden; four values per piece (`lumengrid/glow0-3`, one per corner) say how many
show the far one. They are worked out for the camera of every frame, so neighbours agree. They also make up for a file
written for another height. A file that is too wrong for that is written again at once and loaded before anything that is
not on screen, and a piece that waited unseen is brought up to date before it takes over.

**Cost.** The number of lights drawn stays the same. About 390,000 of 850,000 lamps held near Los Angeles are stored twice; whether hidden
copies cost X-Plane anything is not known outside the sim. The plugin itself takes 0.4-1 ms a frame in cruise and up to
1.5 ms (worst frame 4) with a camera at 2-9 km/s. A narrower zone (a fifth fewer copies) was tried and made the glow lag.

## 11. An outside camera that reloads the city (2026-12-23)

Seen in the sim with the build of section 10: "moving the camera like reloads the tiles". Place and glow were right, but the
lamps themselves were exchanged all the time, and the flight test did not look at that. The log of that flight (12-16 FPS, a
view 100 degrees wide, the camera going between 31 m and 6,400 m several times in 10 s) shows up to 3,400 pieces swapped and
2,600 new instances in 10 s, and X-Plane loading files at our limit for 20-30 s after the camera had stopped.

**Causes.**
- Which lamps a file holds hung on where the camera was when it was written. Every swing made nearly all of them out of date.
- Pieces 3.5-4 km away showed nothing for over 8 s: they waited behind hundreds of files that only refreshed something.
- The distance lights are drawn to went from 129 to 300 km and back with the camera's height, so whole tiles were read again.

**What is done now.**
- Files are written for the whole round an outside view can fly around the aircraft: from above, from four sides and from
  close by, 3.5, 7.5 or 15.5 km out, whichever holds the camera's last minute (`tick_been`, `FarView::round`). Where the camera
  is in it makes no difference, so pieces of any size and age fit each other. Lamps stand 1.25-1.45 x further apart in it.
- The smallest round is used in flight from 1,200 m above the ground on, before anyone looks from outside. In the cockpit
  near the ground files are written for the camera alone, as before.
- First to load is what shows nothing, then what others wait for, then what is on screen, then the rest.
- Files stay loaded for 15 s after their last use, and pieces are joined only 8 s after they were last wanted apart.

`tests/lamp_film.h` films one lamp in eight. Los Angeles, all parts flown in one go at 12 frames per second, the old build
and the new one in the same order. Change: share of the light that comes or goes per second for no reason a viewer could see.
Flips: share of blocks that change by over 15 % from one frame to the next, per second.

| part | change, old | new | flips, old | new |
|---|---|---|---|---|
| cruise, 250 m/s | 0.0 % | 0.0 % | 0.00 % | 0.00 % |
| outside view swings, 3 km/s | 4.3 % | 1.1 % | 0.02 % | 0.01 % |
| the same, 9 km/s | 6.8 % | 2.1 % | 0.13 % | 0.05 % |
| up and down, 4 to 13 km | 4.2 % | 1.6 % | 0.06 % | 0.04 % |
| 1,500 m up, 2 km/s | 5.1 % | 0.6 % | 0.08 % | 0.01 % |
| zoom, 45 to 100 degrees | 7.1 % | 0.4 % | 0.18 % | 0.01 % |
| up and down, 0.8 to 5.8 km | 4.6 % | 1.2 % | 0.08 % | 0.02 % |
| standing still after it | 4.0 % | 0.4 % | 0.06 % | 0.01 % |

What is left is mostly the change to another round: about 8-16 s of lamps coming in, once, the first time the camera goes
further out. Flown again, the same swings at 3 km/s change 0.0 %, and up and down from 0.8 to 5.8 km 0.4 %.

**What it costs.**
- More lights are held: 825,000-850,000 near the aircraft as before, but up to 1,090,000 once the camera has been over 7.5 km
  out (old build: 770,000-870,000 throughout). In two of the user's views (picture tool) a round of 7.5 km has 16 % and 31 %
  more lamps in view, one of 3.5 km 10 % (one view). At 30-40 ns each that is 0.9-1.6 ms and 0.4-0.5 ms a frame. This is an
  estimate. Against it stand far fewer files and instances while the camera moves; neither was measured in X-Plane.
- After a far round the city is a little too bright for a view from close by: up to 9 % of the blocks have over 1.6 x the
  light this one view would get (old: up to 2 %). In the pictures the whole view is 1-11 % brighter.
- The glow is over 1.35 x wrong for 5-9 % of the lights in the parts after a far round, also at rest. If the camera has not
  been that far out it is 0-0.5 %.
- The plugin itself takes 1.0-2.0 ms a frame on average, 5.3 ms in the worst one.

Not known without the sim: how it looks, FPS, and how many files X-Plane really loads per frame (the stand-in finishes 8).
The line "far files:" in Log.txt says which round is used, what was written again and why, and how many pieces had nothing
to show.

## 12. Lights that float and move with the camera (2026-12-23)

Seen in the sim with the build of section 11: lights hung in the air and stood in front of buildings, and all of them moved a
little up or down when the camera was shaken. Two causes.

**Lights drawn nearer the camera** (section 9, against the dark lines of the wires). Up to 5 % of the way: a light 2 km away
stood 100 m too close, in front of the building that should hide it. It only looked right from the exact place the plugin
thought the camera was at, and X-Plane moves an outside camera after the plugin has read it: every light was one frame behind.
Section 11 made it worse, because pieces next to the camera got it too. The flight test missed it, since it looked from where
the plugin thought the camera was. It now looks from where the camera is one frame later, and measures metres from the real place:

| town, share of lights | with it | now |
|---|---|---|
| 1,500 m up, 2 km/s: off by over half a pixel | 25 %, up to 4.0 px | 0, 0.00 px |
| up and down, 0.8 to 5.8 km | 65 % on average, 99.5 % at worst, up to 6.9 px | 0, 0.00 px |
| furthest piece from its real place | 1,057 m | 0 m |

It is taken out altogether. No light is ever moved; a test checks that. The price: X-Plane's power lines draw their dark lines
through far streets again.

**Heights.** The ground was measured every 250 m (terrain probes) and lamps in between took the average. Against the triangles
of X-Plane's ground mesh, Los Angeles:

| lamps | over 2 m too high | over 5 m | over 2 m too low | highest 1 % |
|---|---|---|---|---|
| +33-119 (LAX, flat), 505,148 | 2.4 % | 0.6 % | 2.7 % | 3.7 m and more |
| +34-119 (hills), 967,234 | 12.7 % | 5.2 % | 7.2 % | 12.4 m and more |
| both, now | 0 | 0 | 0 | 0.0 m |

The mesh was read anyway (water). Now its triangles give each lamp's height (`GroundMesh`): 0.15-0.3 s more per tile, in a
worker, and no probes in the sim. Probes are left for a mesh that cannot be read. Saved tiles are read again once.
Log.txt compares up to 200 lamps near the camera with X-Plane's own ground ("lamp heights against X-Plane's ground").
