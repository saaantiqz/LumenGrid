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

`glow()` in `far_look.cpp` gives side-street lamps that light where it ends (main roads 45 % and motorways 35 % of it, so
they stay the brighter ones). Light per lamp in the 8 km view, 16 km before = 1:

| km | sim before | model before | model now |
|---|---|---|---|
| 12 | 2.9 | 3.2 | 3.4 |
| 13 | 2.2 | 2.3 | 3.4 |
| 14 | 1.6 | 1.3 | 3.3 |
| 15 | 1.1 | 1.0 | 3.0 |
| 18 | 1.0 | 1.0 | 2.6 |
| 25 | 0.8 | 0.8 | 1.7 |

At 5,000 ft a side street lost two thirds of its light between 3 and 7 km. Up to 1.5 x the light from 8.5 km on makes up for
part of it.

**Dark lines.** Long straight dark lines ran through the far streets at 5,000 ft. They lie exactly on X-Plane's power lines
(simHeaven's "aerials" and the road overlays): it draws their wires at least a pixel thick out to 20 km, and they cover the
lights behind them. Our own rule leaves no such gaps: with every lamp drawn the picture tool showed none.

Lights 5–24 km away are now drawn a little nearer the camera (`pull_for`), 35 m higher than the lamp and so in front of the
wires, and that much smaller, so each one stays where it is on screen. Hills still hide them, except for their top 35 m.
That X-Plane draws its wires before the lights (so that this helps) is likely, but only the sim can show it.

**Cost.** Lights in view and held are the same as before in all three views. Files written again in simulated flights:

| | before | now |
|---|---|---|
| 5,000 ft, 130 m/s | 24.7 /s | 25.3 /s |
| 27,000 ft, 230 m/s | 24.3 /s | 27.0 /s |
| 37,000 ft, 235 m/s | 18.8 /s | 22.5 /s |

Pieces moved to follow the camera: 300 per second at 5,000 ft, 20–45 higher up. X-Plane's log gives 1 µs for such a call.
