# 06 – Far lights and loading: research

2026-12-22, branch `far-lights`. No plugin code was changed. Only the picture tool (`tests/view_tool.cpp`,
`tests/look_sim.h`) was rewritten.

Words used here: **proven** = shown by code lines plus numbers. **Likely** = the numbers point there, but something
is missing. **Unknown** = could not be checked without the sim.

## 1. Short answer

| # | What you see | Cause | Status |
|---|---|---|---|
| 1 | Near and far look like two plugins | Sum of 2, 3, 6 and 7 | Proven |
| 2 | Highways stop | LumenGrid places **no highway lamps at all**, anywhere. A rule in the road reader throws freeways away | Proven |
| 3 | Wavy columns | Far lamps are merged into square cells lined up north/east. One dot per cell makes a grid | Proven |
| 4 | Layers, spacing in steps | Cell size jumps with distance: 88 → 200 m at 25 km, 320 m at 40 km, 700 m at 120 km | Proven |
| 5 | Orbs | Merged dots get much brighter as cells grow (typical dot 6,900 cd at 24 km, 115,000 cd at 80 km) | Proven |
| 6 | All dots alike | The same merging evens everything out, **and** side streets are counted as main roads with your simHeaven road file | Proven |
| 7 | More orange with distance | About 75–85 % is X-Plane's haze, 15–25 % is our warmer colour mix | Measured in one screenshot (F) |
| 8 | Blocks turn on | Detail changes one whole square at a time, 15–185 times per second in flight. Far tiles are swapped whole at about 60 km, in full view | Proven (code and log) |
| 9 | Far bands bright, near towns dim | Same as 5: a dot at 55 km reaches the eye about twice as strong as one at 35 km | Proven for Chicago. Your view B itself was not recreated |
| 10 | Chicago too packed | Same as 3 and 6: 69–75 % of the cells are fully surrounded by other lit cells, so the city becomes one even carpet | Proven |

**3, 4, 5, 9 and 10 share one cause: the square merging.** Fixing it once should fix all five.

Also found: from 4 km out to X-Plane's edge, LumenGrid draws lamps on top of X-Plane's own (section 4).

## 2. The test setup

- The flight in the screenshots ran **1.2.1**, not 1.2. It was set to **Ultra** during the flight, with merge boost 0
  and brightness 0.80.
- The screenshots are **not in the repo** (it only has `LGphoto1-3.png`). I used the seven pictures from the chat.
- X-Plane 12.4.4-r2, "drawing range" slider on step 3 of 0–4 (`reno/LOD_bias_rat` 1.5 in `Resources/settings.txt`).
- Lighting mods: Bay's Lighting (FlyWithLua), YALP, ToLissPhoton, and a `lights.txt` merged by another add-on on
  2026-11-15. No script or setting I found changes how far X-Plane draws its lamps.
- Roads around LA come from simHeaven X-WORLD Pro (`XWP_roads_Europe_right.net`, 484,172 road pieces in tile +33−119)
  and `XWP_roads_right.net` (142,590).

### Camera positions found from the pictures

| View | lat, lon | height | heading / pitch / roll | field of view | fit |
|---|---|---|---|---|---|
| D | 34.3056, −118.9512 | 4,600 m | 143.5 / −15.9 / 0.1 | 99° | near parts up to 80 px off |
| E | 34.0648, −118.7022 | 2,667 m | 94.2 / −2.5 / −0.1 | 36° | picture matches |
| F | 34.0180, −118.5198 | 2,290 m | 79.8 / −4.7 / −0.8 | 51° | about 5 px |
| F-off | 34.0110, −118.4735 | 2,285 m | 89.1 / 0.0 / −0.4 | 100° | 2–4 px |

A's camera could not be fitted (four tries), and B and C were not recreated. What I say about those three comes
from looking at the screenshots.

Pictures in `docs/06-pictures/`: sim on top, recreated below, for D, E, F and F-off. They show the same columns, the
same step in spacing and the same freeway end. D is recreated with LumenGrid only: with X-Plane's lamps added, the towns
came out clearly fuller than in the sim (see section 4). Known differences: the tool does not dim X-Plane's lamps towards their
edge, so the change at 21 km looks harder than in the sim, and it has no clouds, terrain or cockpit.

## 3. Highways (problem 2) – proven

`src/scenery/netdef.cpp`:

- line 79 keeps only the road variants for "0 m above ground". For a freeway (type 100) those are `0.0 0` and `0.0 0`:
  two empties. The real ones, `8.0 10003` and `150.0 10005`, are dropped.
- line 20 (`resolve`) then looks for road type 0, finds nothing, and returns "no road".
- `src/lamps/placer.cpp:342`: `if (!rt) continue;` – no lamps and no traffic.

The [.net description](https://developer.x-plane.com/article/vector-network-net-file-format-specification/) does not
say what type 0 means. "Nothing at ground level" is my reading of it. X-Plane's own default `roads.net` has the same
pattern for types 100, 101, 110 and 111, so this is not only a simHeaven problem. The rule has been there since the
first spike (d540c08), and no test covers it.

Highway lamps in nine tiles checked (Chicago, Paris, Rome, Tokyo, Frankfurt, New York, and the LA ones from your
cache): **0**.

| Tile | km of road skipped | of that freeway (100) / ramps (110) |
|---|---|---|
| LA +34−119 | 1,331 | 110 / 900 |
| LA +33−118 | 595 | 50 / 438 |
| San Francisco | 1,104 | 165 / 645 |
| Chicago | 1,511 | 230 / 322 |
| New York | 1,152 | 451 / 321 |
| Frankfurt | 974 | 94 / 123 |
| Paris | 1,347 | 78 / 109 |
| Rome | 525 | 6 / 2 |
| Tokyo | 1,670 | 421 / 928 |

The rest is mostly rail-like types.

**The blue-white freeway in F:** X-Plane's lamps (13,000–24,000 cd, colour 0.60 0.72 0.93) can be followed to 20.5 km.
Past that LumenGrid has 0 lamps on it.

**The orange road in F:** ends at 18.0 km. LumenGrid does have lamps there, but keeps X-Plane's orange only to about
7 km (`xp_weight`, `spike_stream.cpp:543`). After that the colour is ours: of 1,203 such lamps near LA, 210 are stored
as orange and 835 as white. So the road turns white and disappears.

## 4. Where X-Plane's lamps end, and doubled lamps

- In F-off X-Plane's lamps end on a **circle about 21 km around the camera** (20.9–21.3 km in the middle of the
  picture, 19–21 km on the left). Lit pixels fall from 40 % at 18–20 km to 1.4 % at 22–24 km.
- The circle moved with the aircraft and did not change with zoom (51° in F, 100° in F-off).
  The light on the ground is another matter: it ends closer, and a wide view ends it sooner (docs/07 section 10).
- The lamp objects themselves say 750 m (`ATTR_LOD 0 750`). X-Plane's docs say it
  [may draw lights farther than that](https://developer.x-plane.com/article/lighting-level-of-detail/).
- **What decides the 21 km: not solved.** The drawing-range slider sets a factor of 5 / 3.375 / 2.25 / 1.5 / 1, so it
  very likely plays a part.
- **Height also seems to matter – likely, not proven.** With the same settings, D (4,600 m) and the cruise views B and
  C show no X-Plane freeway or street lamps, while A, E, F and F-off (2,300–3,000 m) do.
- **Our code does not know this distance.** `spike_stream.cpp:112–115` assumes a fixed 750 m rule that stretches the
  same way for both. The docs and the measured circle contradict that.

**Doubled lamps – proven.** `spike_stream.cpp:1056`: only the two nearest detail steps leave a hole for X-Plane's
lamps. From 4 km on there is none, so between 4 and 21 km ours sit on top of X-Plane's. In F, a recreated picture with
both fits the screenshot better than either one alone in all 13 windows from 10 to 15 km. Example at 10.2 km: both
0.766, X-Plane only 0.757, LumenGrid only 0.647. Past 17 km "LumenGrid only" fits best, because X-Plane's lamps fade
near their edge.

## 5. Columns, layers, orbs (problems 3, 4, 5, 9, 10) – proven

`lamp_obj.cpp:297` and `:353` put every lamp in a square cell, `floor(x / cell)`, `floor(z / cell)`, lined up with
north and east. Each cell becomes one dot. Cell sizes are in `kBands` (`spike_stream.cpp:98`).

One 8 × 8 km neighbourhood in LA (Hawthorne/Inglewood), followed through every step:

| Cell | from | dots per lit km² | lamps per dot (middle) | dots more than 15 m from a real street | dots lined up north/east (0 none, 1 perfect) | bright : dim |
|---|---|---|---|---|---|---|
| real lamps | – | 586 | 1 | 13 % | −0.21 | 4.5 |
| 35 m | 6.5 km | 381 | 1 | 18 % | 0.09 | 4.5 |
| 56 m | 10 km | 299 | 2 | 27 % | 0.18 | 4.8 |
| 88 m | 16 km | 198 | 2 | 48 % | 0.17 | 4.6 |
| **200 m** | **25 km** | **27** | **22** | **76 %** | **0.89** | **1.9** |
| 320 m | 40 km | 11 | 53 | 73 % | 0.90 | 2.2 |
| 700 m | 120 km | 2 | 256 | 79 % | 0.93 | 1.7 |

**The break is at 25 km.** Seven times fewer dots, three out of four not on a street, everything lined up, and the
difference between bright and dim gone. In F the visible change sits at 27 km (edges move ±15 % per piece).

The columns are not LA's streets. Cities without a grid get the same lines:

| City | lined up, real lamps merged at 88 m | at 200 m | at 320 m |
|---|---|---|---|
| Chicago | 0.05 | 0.84 | 0.81 |
| Paris | 0.06 | 0.86 | 0.90 |
| Rome | 0.06 | 0.80 | 0.84 |
| Tokyo | 0.04 | 0.84 | 0.88 |
| Bad Homburg (small town) | 0.07 | 0.47 | 0.46 |

**Orbs and bright far bands.** `merged_cd` (`lamp_obj.cpp:273`) lets a dot grow with cell size (`1.3 × (cell/88)^2.3`).
Typical merged dot in F: 6,900 cd at 24 km, 30,000 at 36 km, 43,000 at 50 km, 115,000 at 80 km. Measured peaks in the F
screenshot: 143 at 9 km, 94 at 21 km, then flat at 85–99 all the way to 100 km. Real lights keep getting dimmer.

Chicago from FL350, High: average dot 64,646 cd at 30–40 km and 312,336 cd at 50–60 km. Divided by distance squared,
the farther one is about twice as strong.

## 6. Main roads look like side streets (problem 6) – proven, new

`netdef.cpp:69` counts every car line in the road file as one lane. simHeaven writes one line **per car model per
lane**. Its 8 m wide side street (type 82) has two lanes and four lines, so LumenGrid sees "4 lanes" and calls it a main
road (`placer.cpp:317` and `:438`). Its 12.5 m road (type 50) has two lanes and six lines and becomes a "motorway".

In LA tile +33−119:

- 7,544 km of small side streets count as main roads. They get main-road traffic, car parks and bright corner lamps.
- 52,583 corner lamps of 19,500 cd (from `placer.cpp`, "corner lamps") against 10,044 real main-road lamps. X-Plane's
  own lamps there have 6,900–11,200 cd.
- The real wide roads (types 10, 20, 30, 40, 50: about 2,800 km) have no lamps in simHeaven's file. LumenGrid gives them
  only sparse, dim side-street lamps.

So the order is upside down: side streets bright, main roads dim. X-Plane's default road file has one line per lane in
the types I checked, so people without simHeaven don't get this one.

## 7. Orange (problem 7)

- Our own far colour is the same at every distance (1 : 0.75 : 0.54, linear light). It does not get more orange.
- It is warmer than X-Plane's lamps in LA (1 : 0.86 : 0.74), and that jump happens where ours take over.
- X-Plane's haze removes blue: 88 % of the green and 65 % of the blue are left at 23 km, about 67 % and 26 % at
  100–200 km. X-Plane's own lamps in F-off redden the same way between 8 and 20 km.
- Share in F: about 75–85 % haze, 15–25 % ours.
- **Unknown:** how much of the haze comes from Bay's Lighting (it changes turbidity and scattering). Needs one sim test.

## 8. Loading (problem 8)

From the flight log and the code:

- On the ground, all lights were in place 92 s after X-Plane finished loading.
- In flight 15 to 185 pieces per second changed detail (15–55 on the descent, up to 185 low on approach). Each one replaces every dot in a
  square at once, and because merged dots sit in new places, you see it.
- Far tiles are read coarsely and read again completely at 60 km (`kDeepenM`, `spike_stream.cpp:1420`). In the log 14
  tiles swapped at 53–78 km while lights were drawn to 257–340 km. Reading and building took 0.1–7.6 s each.
- **Flying slower or loading faster does not fix this.** The swaps happen in view by design. Speed only changes how
  many there are per second.
- Turning, banking, zooming and switching windows load nothing on High and Ultra: detail depends on distance only.
  Medium and Low also merge along the view, which can make lights move when turning.
- Freezes: 43+ slow frames, nearly all one X-Plane "create instance" call (50–600 ms, worst 2,425 ms), often while
  X-Plane loaded its own scenery. Fewer creations mean fewer chances for this.

## 9. Real photos (links only)

- [LA from a plane window, arriving at LAX](https://commons.wikimedia.org/wiki/File:View_of_Los_Angeles_by_night.jpg)
- [LA at night from the air](https://commons.wikimedia.org/wiki/File:Los_Angeles_night_aerial.jpg)
- [City grid from a plane window, titled Los Angeles](https://commons.wikimedia.org/wiki/File:Aerial_View_of_Los_Angeles_Lights.JPG)
- [Chicago from an airplane](https://commons.wikimedia.org/wiki/File:Aerial_view_of_Chicago_at_night_from_an_airplane_02.jpg)
- [Chicago area at night](https://commons.wikimedia.org/wiki/File:Aerial_view_of_Chicago_area_at_night_2.jpg)

What they share: main roads are bright lines you can follow to the horizon. Side streets are much dimmer and turn into
fine texture. City edges are ragged, dark gaps stay dark, and there are no even dots anywhere. The pages don't give the
height, so I can't say they match ours exactly.

## 10. The "before" numbers

**Not a full benchmark.** X-Plane was not running, so FPS for these exact scenes is still missing. Light counts come from
the picture tool, High quality. "Idea" is section 11, option B.

| Scene | lights in view now | idea | lights held now | idea |
|---|---|---|---|---|
| LA, view F | 126,947 | 59,076 | 355,527 | 178,983 |
| LA, view E | 69,662 | 51,284 | 243,096 | 154,874 |
| LA, view D | 103,747 | 100,722 | 201,042 | 201,324 |
| Chicago FL350 (one tile only) | 26,729 | 36,058 | 39,909 | 49,102 |
| Chicago FL350 (all tiles) | 54,088 | not run | 288,313 | not run |
| SFO climb | 73,042 | not run | 176,648 | not run |
| KLGA approach | 160,705 | not run | 567,924 | not run |
| EDDF approach | 77,798 | not run | 321,263 | not run |

The idea counts assume ours start at X-Plane's edge (21 km, and 9 km in D). They fall mostly because nothing is doubled.

Measured in the sim earlier:

| Source | Scene | Cost |
|---|---|---|
| This flight, Ultra | near F, 418,000–463,000 lights held | 62–67 ms on, 45.9 ms off |
| Suite, 2026-12-21, no view merging (like High) | LA 2,000 m | +12.1 ms |
| same | KLGA approach | +12.1 ms |
| same | EDDF approach | +8.7 ms |
| same | FL350 Germany | +5.6 ms |

X-Plane needs roughly 30–40 ns per light in view.

## 11. Options

FPS numbers here are **calculated** from light counts, not measured.

### Highways
| | Good | Bad | Cost |
|---|---|---|---|
| **A. Read the raised road variants, skip the empty ones (recommended)** | Real positions, X-Plane's own lamp types | New lamp cache, so the first load after the update reads everything again | small: a few thousand lights in view, some RAM |
| B. Draw a line along freeways ourselves | Independent of road files | Guessed lamps, won't match X-Plane | same |

### Road classes
| | Good | Bad | Cost |
|---|---|---|---|
| **A. Count real lanes (different positions across the road) and use the width (recommended)** | Main roads and side streets the right way round | Near view changes a little: fewer bright corner lamps on side streets | fewer lights |

### Far look
| | Good | Bad | Cost |
|---|---|---|---|
| A. Keep squares, shuffle the dots and soften the steps | Small change | Hides the columns only. Still no streets, still orbs | none |
| **B. Real lamps, fewer with distance (recommended)** | Every dot sits on a real street. Main roads and freeways are kept longest. Dots never move. No orbs | Biggest change. Light numbers need tuning per quality level | F about −2.4 ms, E −0.6, D 0, Chicago about +0.3 |
| C. Merge along each road | Also on streets, exact total light | Dots still move at every step, more work when building | about the same as now |
| D. Glowing ground texture very far out | Cheapest | Tried before: looked like glowing sheets | lower |

Pictures of B: `E-sim-top-idea-bottom.jpg`, `F-sim-top-idea-bottom.jpg`, `Chicago-now-top-idea-bottom.jpg`. It is a rough
preview. Side streets thin from 4 km, main roads from 16 km, freeways from 20 km. With side streets from 7 km it looked
fuller but needed 153,000 lights in E, more than twice today's.

RAM for A + B: lamp data up to about +50 % around LA (roughly +100 MB), an estimate from the number of new points.
Loading time: not measured.

### Edge where X-Plane's lamps stop
| | Good | Bad | Cost |
|---|---|---|---|
| **A. Learn the rule (slider, height), start ours there with a soft overlap (recommended)** | No doubled lamps, no ring | Needs the sim test below. The slider has no public dataref I know of, so it would be read from X-Plane's settings file | saves lights |
| B. Keep the overlap, copy X-Plane's colour and brightness exactly | Works without knowing the edge | Overlap stays too bright, costs double | as now |
| C. A slider for the user | Simple | Everyone has to tune it | as A |

If the test gives no clear rule, B is the fallback.

### Loading
| | Good | Bad | Cost |
|---|---|---|---|
| A. Load earlier and faster | Small change | Changes still happen in view | more RAM |
| **B. Detail steps that only add lamps, each fading in (recommended, needs far look B)** | Nothing moves or vanishes. New lamps come up from dark. Far tiles don't get swapped | More pieces to manage | expected fewer X-Plane create calls, to be measured |

## 12. Recommended order

One commit and one test each, with pictures after every step that changes the look.

1. Highway lamps
2. Road classes
3. Far look: real lamps, fewer with distance, no growing brightness
4. Edge handover (after the sim test)
5. Loading: detail that only adds, with fades
6. Low, Medium and VR, then tests, benchmark, README, release notes and zip

### Where two of your goals pull against each other

- **Colour.** X-Plane uses the same lamp colours worldwide; ours are regional. Both at once means a colour change
  somewhere. My plan: X-Plane's colour wherever we copy one of its lamps, regional colours for the lamps we add. The
  other way is to blend to regional colours over about 20 km past the edge.
- **Main roads that simHeaven leaves dark.** In real photos they are the brightest lines. Lighting them only far away
  would show a change at the edge. My plan: light them properly from 750 m out, where LumenGrid already puts a few dim
  lamps today. That changes the near view a little.

## 13. Other things found

- After quick quality changes the log has 5 × `Unknown object for XPLMUnloadObject` (lines 18499–18503). Possible bug in
  how we release light files. Not traced yet.
- Some lamps at highway junctions (`JUNC_OBJECT` in the road files) are not read.
- The lamp cache keeps up to 4 old copies of a tile: 277 files, 1.3 GB of the 1.5 GB limit. The oldest are deleted by
  itself when the limit is reached. The `generated` folder is emptied at every start, so its leftovers are harmless.
- The far look depends on the user's road file. Default roads, simHeaven left- and right-hand versions and others all need a test.
- The picture tool repeats some tables from the plugin. It stops with an error if they no longer match.

## 14. Sim test list

Night, clear sky, over LA, your normal settings and zoom. "Off" means LumenGrid lamps off, as in F-off.

1. Climb towards the city. At 6,000, 8,000, 10,000, 13,000 and 16,000 ft: pause, lamps off, look ahead and a little
   down, screenshot, lamps on, continue.
2. Paused at about 8,000 ft, lamps off: move X-Plane's drawing range slider one step down, screenshot. One step above
   your normal setting, screenshot. Put it back.
3. Same spot with Bay's Lighting off: one screenshot with lamps on, one with lamps off.
4. Same spot, everything normal: run the command `lumengrid/benchmark` (75 seconds).

Good for 1 and 2: the distance where X-Plane's lamps stop can be read from each picture. Results go here.
