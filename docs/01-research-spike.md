# Checkpoint 1 — Research spike (part 1: desk research)

Status: desk research done. The test plugin (100,000 points) and its measurements are **blocked**: no C++ compiler or CMake is installed on this PC (see §6).

This plugin is being built and optimized by Claude.

## 1. Environment found

| Item | Found |
|---|---|
| X-Plane | 12.4.4-r2 (build 124419), Vulkan, `D:\SteamLibrary\steamapps\common\X-Plane 12` |
| GPU / driver | AMD Radeon RX 9060 XT, Vulkan 1.4.359, driver 2.0.416, "Vulkan with async compute" bucket |
| SDK | `C:\XPlaneSDK` = XPLM 4.3.0 (needs XP 12.4.0+; matches) |
| LA tile | `Global Scenery\X-Plane 12 Global Scenery\Earth nav data\+30-120\+34-119.dsf` (10.9 MB), also +33-118 (13.0 MB) |
| Other plugins of interest | YALP, ToLissPhoton, X-Camera, ImmersiveLights (not opened: no code, data or file formats of it are read) |
| Compiler / CMake | **None.** `C:\Program Files\Microsoft Visual Studio\18` is empty, vswhere finds no install, no cmake/cl/ninja on PATH |
| Disk | C: 13.7 GB free, D: 107 GB free |

## 2. The real photos you attached: what I see

**Photo 1: Manhattan and Brooklyn on approach, about 1,500–2,500 m, looking north-east.**
- Streets are mostly **neutral-white LED** dots (NYC converted its cobra-heads to 3000/4000 K LED around 2013–2017). Warm-gold areas are scattered, not dominant.
- Bridges and waterfront highways read as **continuous necklaces of points**, brighter than the street grid.
- Water is **pure black**, and every shoreline is razor-sharp.
- Midtown and Lower Manhattan are dominated by **building light** (windows, signs). That is X-Plane's job, not this plugin's, and the plugin must not try to imitate it with street lamps.
- The far field (Queens, Long Island) is a fine carpet of points that **fades into a grey-brown haze**, with a faint glow above the horizon. That glow is skyglow, which YALP covers, so it's out of scope here.
- Green and blue accents are a sports field and landmark lighting. Floodlit sports fields read as small, very bright, white-green patches.

**Photo 2: a US downtown with an orange freeway (looks like Atlanta), about 3,000–5,000 m, looking along the freeway.**
- The **freeway is deep orange and continuous**: still high-pressure sodium, as state DOT highway lighting often is.
- The **street grid is mostly white LED**, with orange arterials and patches mixed in. This is the typical US mix in 2024–2026: city streets converted to LED, highways not yet.
- Streets read as **dotted lines**, and lamps along a street merge into a line only far away.
- **Parking lots and stadiums are bright white clusters.**
- **Tree-covered suburbs are dark**: lamps are partly hidden by canopy, so lit density drops a lot outside the core.
- Beyond about 15 km a **grey haze veil** lifts the black level and the lights get dimmer and finer, but they stay points.

**Photo 3: the LA basin under the wing, about 2,000–3,000 m, looking across the grid.**
- An extremely **dense carpet of points**: LA's 1-mile arterial grid reads as brighter lines in a field of residential dots.
- The **colour mix is mostly white**: the City of LA is 98 % LED. Some warm points remain (County areas use 2,700 K, plus private and commercial sodium).
- **No blobs.** Even at the horizon it is a fine texture, dimmed by haze, and the horizon line sits under a blue-grey haze band.

**What this changes from the written spec ("sodium gold dominant, 65 % of districts sodium"):** for LA in 2026, real life is **LED-dominant on streets and sodium on many highways**. The regional table should default the US West to about 85–90 % LED streets and about 50 % sodium highways, not 65 % sodium districts. The "65/35" split stays a setting (district variety) and can be the default for regions that are still mostly sodium.

## 3. Real-world data (first pass, more to add before tuning)

| Topic | Finding | Source |
|---|---|---|
| City of LA | Street lighting is 98 % LED. Post-top retrofits are 4,000 K. Residents complain the new LEDs, near 4,000 K, look harsh white | [LA Bureau of Street Lighting, LED program](https://lights.lacity.gov/connected-infrastructure/led_program), [LA Bureau of Street Lighting](https://lights.lacity.gov/residents/stlighting_and_benefits_of_stlights), [DOE: LA LED program](https://www.energy.gov/node/936751), [EW Web](https://ewweb.com/green-market/lighting/article/20922746/la-street-lights-changing-to-leds), [LA Times via Westfield](https://goodfest.westfield.com/2026/05/l-a-s-golden-streetlights-have-turned-harsh-white-homeowners-arent-happy/), [Architect: LEDs make inroads](https://www.architectmagazine.com/technology/lighting/leds-make-inroads-into-streetlighting_o/) |
| LA County (unincorporated) | 2,700 K fixtures, 96 % converted | [LA County Public Works](https://pw.lacounty.gov/projects/led-streetlight-conversion/), [LED Conversion FAQ](https://pw.lacounty.gov/projects/uploads/2026/02/LED-Conversion-FAQ.pdf) |
| Europe from the ISS | Astronaut DSLR photos 2012–13 vs 2014–20 show a strong shift to whiter light in Italy, Ireland and the UK, and the least change in Belgium and Germany (Germany still has many fluorescent and mercury lamps) | [Physics World](https://physicsworld.com/a/led-streetlights-are-increasing-blue-light-pollution-in-europe/), [ESA](https://www.esa.int/Science_Exploration/Human_and_Robotic_Exploration/ESA_astronauts_help_map_Europe_s_light_pollution_from_space), [ESA London decade](https://www.esa.int/ESA_Multimedia/Images/2022/London_at_night_A_decade_of_changes_in_street_lighting) |
| Luminaire output | A modern 150 W LED cobra-head is about 22,000 lm, B3-U0-G3 (zero uplight), and replaces 400 W HPS. Typical residential heads are 3,000–8,000 lm | [LED Lighting Supply product sheet](https://www.ledlightingsupply.com/led-outdoor-lights/led-street-lights/150-watt-led-cobra-head-light-22700-lumens-5000k-100-277v) |
| Light distributions | Measured IES LM-63 files for real cobra-heads and area lights (candela per angle) are public: these give the per-type angle curves | [Cooper IES set (mirror)](https://amper.ped.muni.cz/jhollan/light/ies2/cooper-lighting/streetworks/tab/rcl1sac.txt), [LRC NLPIP report](https://www.lrc.rpi.edu/programs/NLPIP/PDF/VIEW/SRParking.pdf) |

Still to do before tuning (step 6): candela curves per type taken from LM-63 files (full-cutoff LED vs semi-cutoff HPS cobra-head), a regional LED-share table for western USA and the EU countries you fly to, and dimming schedules.

## 4. Turning off X-Plane's own street lights: evidence

Checked in the order you asked:

**4.1 Dataref or SDK setting: none.** `DataRefs.txt` (XP 12.4.4) has only `sim/graphics/scenery/percent_lights_on`, and it is **read-only**. There is no writable switch for road or street lights. `airport_lights_on` is writable but only for airports.

**4.2 Library override pack: works, and it's the supported mechanism.**
- The road networks `Resources/default scenery/1000 roads/roads.net` and `roads_EU.net` do not draw lamps themselves. They place lamp **objects through library paths**, and **all street lamps go through 14 paths under `lib/g10/streetlights/`**:

  | Library path | Uses in roads.net + roads_EU.net |
  |---|---|
  | `ResLt1V1.obj`, `ResLt1V2.obj` | 622, 611 |
  | `ResLt3.obj`, `ResLt2.obj`, `ResLt2Dim.obj`, `ResShort.obj` | 420, 304, 104, 8 |
  | `HwyLt1BarMnt.obj`, `HwyLt2BarMnt.obj`, `HwyLt3BarMnt.obj` | 252, 262, 10 |
  | `HwyLt1GndMnt.obj`, `HwyLt2GndMnt.obj` | 4, 4 |
  | `RmpLt1BarMnt.obj`, `RmpLt2BarMnt.obj`, `RmpLt1GndMnt.obj`, `RmpLt2GndMnt.obj` | 34, 34, 10, 10 |
  | `PrimaryLt1.obj` | 52 |

- Traffic signals use other paths (`objects/lights/Traffic*.obj`), so they are **not touched**. Area floodlights (`lib/g10/streetlights/AreaFlood*.obj`, `ParkingLot.obj`) are placed by autogen and airports. Those stay as X-Plane draws them unless we decide to replace them too.
- Each lamp object holds the pole mesh and one `LIGHT_NAMED` (for example `LPS_street_light`, `Hwy20Deg1_var2`).
- **Plan:** our plugin ships a scenery pack `Custom Scenery/<plugin>_StreetLightOverride/` whose `library.txt` `EXPORT`s those 14 paths to **pole-only objects with no light**. Roads, poles in daylight, traffic lights and cars are unchanged. Nothing in the X-Plane folder is edited. Deleting that pack restores the default completely.
- **Pole meshes:** we don't redistribute Laminar's art. On first run, the plugin's tool generates the pole-only objects from **your own installed copies** into its own pack, dropping only the `LIGHT_NAMED` lines.
- **Limitation found:** libraries load at sim start. So "Replace X-Plane's street lights" changes only after a restart, and a plugin failure in flight can't bring X-Plane's lights back by itself. **Fix to test:** keep the original light in the override object but wrap it in `ANIM_hide` driven by a dataref the plugin publishes. If the plugin is off or crashes, the dataref reads 0 and X-Plane's lights show again. This costs X-Plane a per-object animation check, so it gets measured (step 5) against the static version.
- **Conflict to check:** custom packs that export the same paths, for example `1 KDFW_2_Street_Lights - Aerosoft`. Load order in `scenery_packs.ini` decides which wins. This needs a check at start-up, with a log line.

**4.3 Other methods:** not needed while 4.2 works.

## 5. Drawing path A vs B: what the docs say (to be measured)

From Laminar's docs ([XPLMDrawingPhase](https://developer.x-plane.com/sdk/XPLMDrawingPhase/), [Plugin guidance for OpenGL drawing](https://developer.x-plane.com/article/plugin-guidance-for-opengl-drawing/), [Drawing rules](https://developer.x-plane.com/article/drawingrules/)):

- `xplm_Phase_Modern3D` is **supported under Vulkan** (not Metal). Drawing goes through OpenGL that X-Plane bridges into Vulkan. Laminar warns of "potentially substantial performance overhead" and says it is "not recommended unless absolutely necessary".
- The depth is **reverse-float-Z** (`is_reverse_float_z` = 1: 32-bit float depth, GL_GEQUAL, range 0..1), so lamps can be depth-tested against terrain and buildings.
- The callback may run several times per frame (reflections only if we opt in; Modern3D gets no shadow pass). GL state must be restored, and the FBO comes from `sim/graphics/view/current_gl_fbo`.
- The docs say **nothing about HDR exposure or fog** for this phase. Matching them must be measured (step 1, part 2).
- Path B's tool is **XPLMInstance**, which Laminar calls "the best interface for drawing stuff in the 3-d world". But each light still goes through X-Plane's CPU light path, which is exactly the cost you measured.

**Path A is still the preferred path. Before choosing, the test plugin must measure:**
1. main-thread cost of the Modern3D callback with 100,000 instanced points (one draw call),
2. GPU time (GL timer queries),
3. a side-by-side screenshot against X-Plane's `LPS_street_light` at 1, 5 and 20 km, to see whether exposure and fog match.

**Brightness reference:** X-Plane already defines its lamps photometrically in `lights.txt`. For example `LPS_street_light` is a 14,500 cd billboard plus 375 cd spill, `Hwy20Deg1_var2` is 35,500 cd, and `lantern_street_light` is 27,500 cd. So "same brightness as X-Plane at hand-off" has numbers to aim at. These are X-Plane's values, not ours, and are used only for comparison.

### 5.1 Result on your PC (2026-12-09): path A is not possible in X-Plane 12.4.4 Vulkan

Measured with the spike plugin over LA at 2,000 m, paused, Log.txt:

```
register Modern3D after=1 before=1, Window(2D control)=1
callbacks modern3d_after=0 modern3d_before=0 window2d=150   (every 5 s, for every 5 s window)
```

- X-Plane **accepts** the `xplm_Phase_Modern3D` registration but **never calls it**: 0 calls, before or after.
- The 2D control phase runs every frame (150 calls per 5 s at 30 FPS). So the plugin itself works.
- This matches XPParticles' note that "X-Plane 12 doesn't call the plugin 3D drawing step" ([XPParticles](https://github.com/hjman65/XPParticles)).
- The only ways left to draw in 3D yourself are a Vulkan layer (forbidden by the ground rules) or a 2D overlay. A 2D overlay has no depth: lamps would show through terrain, clouds, the aircraft and the cockpit. Both are rejected.

**Other spike results that still hold:**
- **Coordinate transform:** one affine map per 20 km chunk, ECEF to X-Plane local, built from 7 `XPLMWorldToLocal` calls, has a **5.4 cm** max error across ±15 km and up to 11 km height. That's good enough for camera-relative placement of OBJ instances.
- **Terrain probes:** about 3 µs per lamp on the main thread (100,000 lamps ≈ 300 ms, spread at 2 ms per frame). That's fine for a spike but not for production: production heights come from the DSF mesh on the worker thread.

**Decision: path B. X-Plane draws the lamps; the plugin sends far fewer, smarter objects through `XPLMInstance`.**

X-Plane then applies haze, fog, HDR exposure and depth (terrain, clouds, aircraft) itself, exactly as for its own lights. That gives "one consistent look" for free.

Two variants get measured next, one change at a time:
- **B1 – light-based:** OBJs whose `LIGHT_PARAM`/`LIGHT_CUSTOM` lights are sub-pixel clusters merged into one light with the summed intensity. The cost is about 0.1 µs per light on the main thread, so the count must stay in the low thousands near the aircraft.
- **B2 – emissive-geometry:** one OBJ mesh per tile and LOD band of tiny lit quads, using XP12 `GLOBAL_luminance` in cd/m² for physically based brightness, with thinning baked into the per-LOD meshes. The main-thread cost is per instance, not per lamp, so a few hundred instances can cover 500 km.
- **Main risks:** minimum on-screen size and shimmer, because geometry has no "at least N pixels" rule. The fix to test is sizing each LOD band's quads to about 1 pixel at that band's distance.

### 5.2 Path B measured on your PC (2026-12-09)

**Setup:** 100,000 test lamps in 25 chunks of 4 × 4 km over Inglewood. Viewpoint at 2,000 m, 15 km west, paused. X-Plane was vsync-capped at 30 FPS (33.5 ms frames), so cost is measured as **X-Plane's whole main-thread CPU per frame** (`QueryThreadCycleTime`), not as frame time. The table shows the stable windows from Log.txt.

| Mode | Instances | Main-thread CPU, ms/frame (5 s averages) | GPU ms (X-Plane estimate) | Plugin's own µs/frame |
|---|---|---|---|---|
| OFF (X-Plane default lights only) | 0 | 15.5, 16.1 | 12.0–13.4 | 3.5 |
| **B1**: one `spot_params_bb_pm` light per lamp | 25 | 17.0, 17.2, 17.3, 18.0 (one 20.6 outlier) | 12.0 | 3.4 |
| **B2**: emissive octahedra, 4 distance bands | 100 | 14.6, 14.7, 14.9, 15.5, 15.7 | 10.7–18 (noisy) | 4.0 |

**Automatic benchmark (same view, hands off, 12 s per phase, first 4 s discarded, about 240 frames each):**

| Phase | Main-thread CPU ms/frame: avg / median / p95 | GPU ms (estimate) |
|---|---|---|
| OFF | 13.77 / 13.64 / 15.36 | 16.8 |
| B1 (100k lights) | 18.69 / **17.84** / 24.55 | 17.2 |
| B2 (100k mesh lamps) | 13.93 / 13.80 / 15.56 | 18.2 |
| OFF (again) | 14.04 / 13.83 / 16.28 | 16.8 |

**Findings:**
1. **B1 costs about +4.1 ms main-thread per 100,000 lights (median, against the mean of the two OFF medians), about 41 ns per light, and +8.7 ms at p95.**
   - That's about 2.5× cheaper per light than the reference add-on's figure (0.1 µs).
   - The 5 s windows vary by ±2 ms even when nothing changes, so this is **one run**. The required 3-run median comes with the checkpoint-2 harness.
   - The earlier estimate of "1.5 ms", from unpaired 5 s windows, was too optimistic and is replaced by this one.
   - **Consequence:** the 0.5 ms target allows only about 12,000 X-Plane lights per frame. Sub-pixel merging (drop lamps evenly, kept ones get the summed intensity) must cut the light count about 20× against 250,000 lamps' worth. That's realistic far away, where one pixel covers many lamps, but not up close. The real number depends on how many distinct lamp pixels a real city produces on screen, which gets measured on real LA roads at checkpoint 4/5.
   - **Fallback, if that's not enough:** report the measured best, and offer the light budget as the documented opt-in trade.
   - **Also:** X-Plane's own street lights cost CPU in the OFF baseline. Turning them off (override pack) gives some of this budget back. To be measured.
2. **B1 looks right.** It uses X-Plane's own photometric billboards: correct pixel size at any zoom, X-Plane's haze, fog, HDR and depth, and the same look as X-Plane's own lamps. Pose error of the chunk instances is 0.18 m max.
3. **B2 is rejected,** even though it costs almost nothing on the CPU:
   - X-Plane refuses distance bands that don't start at 0 m (`W/OBJ: ... first LOD near distance of 2000 ... should start at 0!`). So the large far-band shapes (up to 32 m) were also drawn up close.
   - Lamps are fixed-size 3D shapes, so **zooming in shows them as large glowing pyramids** (see your zoomed screenshot), and they change as the camera moves.
   - Pixel-stable dots aren't possible with world-size geometry.
4. **Loading cost:** loading the 125 generated OBJs (about 80 MB, mostly the B2 meshes) froze X-Plane's main thread for many seconds (one 5 s window had 14 frames averaging 1.8 s). The production design must keep OBJ files small and load them gradually, a few per frame within a time budget. B1 files are small (about 4,000 light lines per chunk).
5. **Terrain probing** used its 2 ms per-frame budget exactly as designed (plugin µs avg 2,010 while probing).

**Fixed-B2 / Hybrid retest (2026-12-09):**
- The LOD fix worked: no X-Plane warnings, and 600 objects loaded in 5.1 s, 4 at a time (worst frame 61.6 ms, down from multi-second stalls).
- **It still looks wrong, so B2 is dropped for good.**
  - Past about 7 km, the bands' shapes (24–72 m wide) are larger than the 40 m lamp spacing, so they merge into a solid glowing sheet.
  - The far carpet is also far brighter than X-Plane's own lights at the same distance. X-Plane applies distance and exposure handling to lights that emissive meshes don't get, so "energy-conserving" mesh brightness doesn't match on screen.
  - The Hybrid handover is a hard visible edge.
- Shrinking the shapes would make them sub-pixel, so they'd flicker and drop out. There's no size that works.
- **What the user saw in B1 is the fake test grid** (uniform 40 m spacing on perfect lines, colours by 2 km square). It's not the drawing method: B1 lamps render the same as X-Plane's own lamps next to them.

**Real roads, LA (checkpoint 3 test, 2026-12-09):**
- **Roads:** 4 tiles, about 2.9 M road chains, 117,927 km of road, 628,389 lamps within 30 km. They come from simHeaven's net3-roads, which excludes the OrthoStream overlay roads.
  - Read time: 2.8 s on a worker thread.
  - Terrain: 35,080 probes, 365 ms of main-thread time in 2 ms slices.
  - Objects: 644 chunk OBJs (106.8 MB) written in 4.3 s, loaded in 7.8 s (worst frame 38 ms).
- **The user's verdict on the look: very positive.**
- **Cost: +12.97 ms main-thread CPU (median p50, 3 rounds; p95 +13.45 ms).** That's 26× over the 0.5 ms budget. GPU time was unchanged (13.6 vs 16.2 ms, noisy).
- **Lights per distance band (sum over all chunks):** 0–5 km 628 k, 5–12 km 450 k, 12–30 km 238 k, 30–120 km 53 k.
  - With roughly 40 ns per light (consistent with the 100 k-light spike), +13 ms means X-Plane is spending CPU on about 300 k lights per frame, so lights out of view are probably not culled before the per-light work.
- **Cost experiment (3 rounds each, same view):**

  | Variant | Main-thread CPU vs OFF (median p50) | Lights in active LOD | Lights in the loaded objects |
  |---|---|---|---|
  | A: `spot_params_bb_pm`, LODs 0–5 / 12 / 30 / 120 km | **+16.4 ms** | 214,742 | about 1.37 M |
  | B: `LIGHT_NAMED LPS_street_light`, same layout | **+301 ms** | 214,742 | about 1.37 M |
  | C: same as A, LOD bands pulled in | **+16.5 ms** | 101,233 | about 1.2 M |

  - **B is ruled out.** Named lights carry a `SPILL_HW_DIR` ground-lighting part, which costs about 1.4 µs per light.
  - **Halving the lights in active LODs (A → C) changed nothing.** So X-Plane's per-frame cost follows the lights *held* in instanced objects, about 12 ns each, not the ones in the active `ATTR_LOD`. In-object LODs don't save CPU.
  - **Mode D:** one OBJ per chunk per band. The plugin picks the band from the camera distance and instances only that band's object, so X-Plane holds only the active lights. Loading is on demand, with hysteresis.
- **Mode D benchmark (3 rounds, 2,000 m view, 2026-12-10):**

  | Mode | Main-thread CPU vs OFF (p50 / p95) | Lights held by X-Plane | ns per held light |
  |---|---|---|---|
  | A (X-Plane picks the LOD) | +16.49 / +19.84 ms | 1,369,352 | 12.0 |
  | D (plugin picks the band) | **+3.90 / +4.20 ms** | 213,912 | 18.2 |

  - D is **4.2× cheaper** than A with the same lamps.
  - D looks slightly dimmer than A beyond 5 km. The user's FlyWithLua sets `reno/LOD_bias_rat` = 4, which stretches A's full-detail band to about 20 km. D ignores that setting, and merged lights look a bit dimmer than the many lights they replace.
  - **Still to fix:**
    - The cost is still above the 0.5 ms target. It scales with lights held, so we need far fewer: about 27k at 18 ns each.
    - The initial load of 1,932 objects froze one frame for 36 s. We must load far fewer, smaller objects.
    - Brightness should match A.
- **E/F benchmark (v0.7.0, 3 rounds, 2,000 m view):**

  | Mode | CPU vs OFF (p50) | Lights held | Plugin's own time p50 |
  |---|---|---|---|
  | D (plugin bands) | +3.19 ms | 213,912 | 190 µs |
  | E (D + view culling) | +4.46 ms | 177,074 | 252 µs |
  | F (E + screen-size bands) | +3.23 ms | 110,281 | 268 µs |

  - Round-to-round noise is about ±1 ms (OFF alone ranged 16.8–17.8 ms).
  - Culling removed only 17 % of lights here (the view faces the city) and did not help. F halved the lights held and also did not help. So below about 200k lights, held lights no longer explain the cost. The remainder is likely per instance/object, or X-Plane already culls off-screen instances.
  - The user saw pop-in with E/F when turning the camera. **E and F are rejected; D stays.**
  - **Load freeze explained:** while loading, the plugin's own frame code peaked at 0.57 ms and its load callbacks at 0.07 ms in total. The single 34 s frame is X-Plane's own startup or scenery loading screen, which our frame timer spans. It is not caused by the plugin.
  - **Next:**
    - Cut the plugin's own 0.19 ms: update a slice of chunks per frame, with no allocations.
    - Test whether the remaining cost is per instance: same lights, 4 km chunks (about 4× fewer instances).
- **Chunk size benchmark (v0.8.0, 3 rounds, 2,000 m view):**

  | Mode | CPU vs OFF (p50) | Lights held | Instances | Plugin's own time p50 |
  |---|---|---|---|---|
  | D2 (2 km chunks) | +3.92 ms | 214,293 | 644 | 71 µs (was 190 µs) |
  | D4 (4 km chunks) | **+6.09 ms** | 236,161 | 177 | 25 µs |

  - 3.6× fewer instances cost *more*, not less. The cost is not per instance.
  - **Model that fits all runs so far:** X-Plane culls whole instances outside the view by itself. The cost is about 25–30 ns per light in on-screen instances.
    - Bigger chunks cull worse (D4).
    - Our own culling (E) duplicated X-Plane's.
    - F's coarser merging (110k held) was cheaper than E (177k) with the same culling.
  - The lean loop cut the plugin's own time from 190 to 71 µs.
  - **Next lever:** fewer lights in on-screen instances, using F-style coarser merging with 2 km chunks and **no** plugin culling (X-Plane's own culling causes no pop-in).
  - **Honest outlook:** 0.5 ms at about 28 ns per light means about 18k on-screen lights for the whole LA view. That is likely too few to keep the look.
- **D2 vs G benchmark (v0.9.0, 3 rounds, 2,000 m view, user had just tried clear weather):**

  | Mode | CPU vs OFF (p50) | Lights held | Plugin's own time p50 |
  |---|---|---|---|
  | D2 | **+9.22 ms** | 216,377 | 76 µs |
  | G (screen-size bands) | **+6.70 ms** | 131,129 | 101 µs |

  - With identical lights, D2 cost +9.2 ms here against +3.2–3.9 ms in the earlier hazy runs. The likely cause is that X-Plane skips lights hidden by haze or fog, so clear weather puts more lights on screen. The cost follows *visible* lights, about 30–40 ns each.
  - G is 2.5 ms (27 %) cheaper than D2 with 39 % fewer lights held.
  - **Conclusion:** X-Plane's own light pipeline costs about 30–40 ns per visible light on this CPU. No arrangement of XPLM instanced lights showing a whole city reaches 0.5 ms.
  - B2 (emissive mesh) measured about +0.03 ms in the same harness. It was rejected only for its look: oversized shapes, too bright, a seam.
  - **Next candidate: hybrid v2.** X-Plane lights only near (every lamp within a few km). The far carpet becomes emissive geometry sized to about 1 px per lamp at its distance, with brightness matched to X-Plane's lights and a soft hand-over.
- **Hybrid v2 benchmark (v0.10.0, 3 rounds, 2,000 m view):**

  | Mode | CPU vs OFF (p50 / p95) | GPU vs OFF | X-Plane lights | Carpet dots |
  |---|---|---|---|---|
  | G (all X-Plane lights) | +3.59 / +2.50 ms | +0.42 ms | 128,001 | 0 |
  | **H (lights ≤ 6.5 km + carpet)** | **+1.28 / +0.09 ms** | +0.07 ms | 23,283 | 104,718 |

  - **Bug in this run:** the carpet drew black. X-Plane needs custom object datarefs registered before the object loads (XPLMInstance.h), and `lumengrid/spike/carpet_gain` was not registered, so ATTR_light_level read 0. The geometry was still drawn, so the cost numbers stand.
  - Fixed in v0.10.1: the dataref is registered in XPluginStart. The flight loop also moved to before the flight model, because X-Plane logged "created an instance during a post-flightloop callback".
- **Decision (2026-12-10): G is the look.**
  - With the far carpet visible (v0.10.1, 2.83× physical gain), H looked thinner than G. The user prefers G: their sim holds a steady 30 FPS cap in LA with G.
  - G costs +3.6 ms (haze) to +6.7 ms (clear) of main-thread CPU at 2,000 m over LA. That misses the spec's 0.5 ms target, and the user is told so.
  - The carpet code (`write_carpet_obj`, mode H) stays as an option for coverage beyond the LA test: the 500 km horizon, high altitude, many cities. Measure again there.
- **Next:** measure the cost per light for each light kind (parameterized `spot_params_bb_pm` vs plain named HW billboard), how it scales with the active-LOD light count, and the per-instance overhead. Then choose a pixel-matched merge scheme that fits the budget.

**Decision: B1, X-Plane's own photometric lights, sent in large chunk OBJs through `XPLMInstance`, with sub-pixel merging to stay under 0.5 ms.**

## 6. Blocker: no build toolchain (resolved)

Fixed: a portable MSVC 14.44, Windows SDK 26100, CMake 4.5.1 and Ninja 1.13.2 are in `D:\LightPluginTools` (see `tools/fetch_toolchain.py`).

The rules say C++17, MSVC, CMake and "nothing installed system-wide". This PC has none of these. Options:

1. **Portable MSVC + Windows SDK + CMake + Ninja in `D:\LightPluginTools`** (about 3–4 GB download from Microsoft's own servers and cmake.org, nothing registered system-wide, delete the folder to remove it). **Recommended.**
2. Visual Studio 2026 Build Tools via the official installer: system-wide, about 6–8 GB on C:, and C: has only 13.7 GB free.
3. You install Visual Studio yourself.

## 7. Next steps (once a compiler is available)

1. Scaffold the repo (CMake, XPLM 4.3, tests).
2. Test plugin: 100,000 points at known coordinates around KLAX in Modern3D. Log main-thread µs and GPU ms. Screenshots at 500 m, 2,000 m, 5,000 m and 11,000 m next to X-Plane's own lamps.
3. Build the street-light override pack and verify, with screenshots, that X-Plane's lamps are gone and traffic signals and cars remain.
4. Recommend A or B with the numbers.

## Streaming to the horizon (0.12.0, 2026-12-10)
G's look, no longer limited to a fixed 30 km test area:
- **Which areas load.** Every 1×1 degree tile within the horizon radius loads, nearest first, on
  low-priority worker threads. The radius is sqrt(2·R·h) + 30 km, kept between 50 and 500 km.
- **Detail levels.** Each tile is a three-level tree: the whole tile, 1/8-degree blocks, and 2 km chunks.
  Distance bands per level use G's merge cells, plus 700 m and 1500 m cells past 120 km.
- **Switching levels.** A level changes only once all its replacement pieces are loaded.
- **Culling.** There is no plugin-side view culling (E/F were rejected for pop-in). X-Plane culls
  off-screen instances itself.
- **Ground height.**
  - Tiles within 60 km use terrain probes.
  - Further tiles use the base-mesh DSF's own terrain vertices, averaged into a 256×256 grid.
  - Checked on OrthoStream's +34-118 tile: about 100 m in the LA basin, 700–900 m in the high desert.
- **X-Plane's street lamps.** They are hidden by our own pack, `LumenGrid_hide_default_streetlights`. It
  overrides the 29 lamp objects that any installed `.net` places (17 `lib/g10/streetlights/*`,
  12 `lib/street/streetlights/*`) with an empty OBJ. X-Plane's files are not edited, and deleting the
  folder undoes it.

**Benchmark** (2026-12-10, LA at about 1,650 m, 3 rounds of OFF then ON, 12 s each, frames capped at 30 fps):

| Round | OFF main-thread p50 | ON main-thread p50 | ON GPU avg |
|---|---|---|---|
| 1 | 16.8 ms | 29.1 ms | 12.3 ms |
| 2 | 19.2 ms | 30.2 ms | 12.2 ms |
| 3 | 19.6 ms | 27.3 ms | 12.5 ms |

- **Cost of the lamps:** +9.86 ms main-thread p50 and +9.07 ms p95 (median of the 3 rounds).
- **Load:** 484,239 lights held, 181 MB of lamp data in RAM.
- **Frame rate:** frames stay at the 30 fps cap (33.6 ms average), so the extra CPU uses headroom and does
  not cost frames.
- **GPU:** lower with lamps ON than OFF (12.3 vs 14.4 ms), because X-Plane's own street lamps are now
  hidden.
- **Plugin's own time:** about 0.31 ms per frame, whether lamps are ON or OFF.
- **Where the lights go:** the 1/8-degree blocks hold 260,497 of the lights. Each block picks its
  detail from its nearest corner, so its far side is over-detailed. This is the first lever if the CPU
  is needed back.
- **The user's verdict:** holding 30 fps, keep the look.

## 0.13.0: X-Plane's lamps up close, the whole world (2026-12-10)
- **Hiding X-Plane's lamps was a mistake.** The user saw that hiding them (0.12.0) removed the road
  light pools and glow, which only X-Plane's named lamps give. Our own objects can't afford spill
  lights: they cost +301 ms. The hiding pack has been removed.
- **New finest level.** Near cells of about 500 m (4×4 per chunk) hold every lamp. Their objects use
  ATTR_LOD 750 → 1,000 km, the same 750 m start as X-Plane's own lamp objects. X-Plane stretches both
  by the same LOD settings, so its lamps cover the closest ring and ours appear where its lamps fade.
  Chunks now start at 4 km.
- **The whole world.** Global Scenery DSFs are 7-Zip + LZMA. They are unpacked by our own decoder
  (`src/scenery/unlzma.cpp`, single-file 7z, plain-header, LZMA coder). Base-mesh roads and terrain
  heights now come from them wherever no overlay or ortho pack covers a tile. The LA Global Scenery
  tile is checked by ctest `scenery_global_dsf`: more than 1,000 road chains, downtown 20–250 m,
  high desert 600–1,200 m.

## 0.14.0: regional mix, dusk switch-on, small realism touches (2026-12-10)
- **Regional lamp mix.** `lamps::region_mix(lat, lon)` gives each region's share of sodium (HPS),
  LED 3000 K and LED 4000 K, separately for residential and highway lamps. There are 17 regions,
  from Los Angeles (98% LED) to Eastern Europe and Africa (mostly HPS).
  - The figures are rough 2026 estimates based on published conversion programmes (section 3); they
    should be refined.
  - The technology is still chosen per 2 km district, so conversions show as patches, the way cities
    convert them.
- **Dusk switch-on.** Each light is in one of 4 switch-on groups, picked from a hash of its position.
  Single lamps therefore switch one by one, and merged far lights switch by block.
  - Each group sits in an `ANIM_hide` block on `lumengrid/spike/dusk` (a per-instance dataref).
  - The value follows the sun's elevation: the first lamps come on at +1.5°, all are on by −3°.
    X-Plane's own street-light switch is used when it is further along, for example under overcast.
  - Instances are updated only when a step changes, 4 times per dusk.
  - **Cost:** 4 animation blocks per object. This is not benchmarked yet.
- **Burned-out lamps.** 1.5% of lamps are dark, as in real cities. This also makes them slightly
  cheaper.
- **Colour drift.** Each light's green/blue varies by ±4%, to mimic aging and LED binning. It is free:
  the colour is written into the light parameters.
- **Plugin time fix (0.13.1).** Origin shifts are now detected through `lat_ref`/`lon_ref`. The far
  reference point jittered and forced every cell to be re-positioned, about 5 ms per frame in the
  A320. A per-step time breakdown is now in the status log.

## 0.14.1: realism from reference photos (2026-12-10)
The user's reference photos were taken from airliners over a US city, a Japanese city, the Gulf and New
York. What they show, and what changed:
- **Arterials and highways read as bright lines.** Their lamp intensity is now about 2× and 3× a side
  street's (30,000 / 43,500 cd vs 14,500 cd). This follows typical wattages: 150–250 W vs 70–100 W
  HPS equivalents.
- **Orange arterial grid over white neighbourhoods.** Arterials take their sodium share 60% from the
  region's highway share and 40% from its residential share, because cities convert side streets
  first.
- **Cool bluish-white districts.** A new colour, cool LED at about 5,700 K, comes from first-generation
  retrofits and much of Asia and the Middle East. It is a regional share, for example 55% in South
  Asia, 40% in China, 35% in Japan/Korea and 20% in the USA.
- **City programmes.**
  - New York City: about 250,000 lamps converted to 4,000 K LED.
  - Chicago: converted to LED as well.
- **Not in scope, by the spec (ground street lights only):** lit windows, coloured facade lighting
  and signs (New York), sky glow. X-Plane and scenery add-ons draw buildings.

## 0.16.0: adaptive split tree instead of fixed levels (2026-12-10)
At the user's request, piece sizes are no longer fixed. Each tile is the root of a quadtree:
- **Split rule.** A node splits into its 4 quarters while the camera is nearer than 4× the node's size,
  down to leaves of about 430 m (depth 8).
- **Bands.** Any node can use any band; the band comes from the node's nearest point. With the 4×
  rule, a node's far side is at most about 1.35× further than its near side. Before, 14 km blocks at
  16 km reached 2.25×.
- **Memory.** Nodes keep lights pre-merged at 1/40 of their size; leaves keep every lamp.
- **Handover.** A node only hands over to its children once all of them are loaded, as before.
- **X-Plane's lamps.** Objects for bands 0–1 (within 4 km) start at ATTR_LOD 750, so X-Plane's own lamps
  still cover the closest ring.
- **Not measured yet.** Compare with 0.12.0's 484,239 lights and +9.86 ms at the LA view.

## 0.17.0: aimed lamps, late night, failing lamps (2026-12-11)
These come from X-Plane's own light definitions (`Resources/bitmaps/world/lites/lights.txt`):
`spot_params_bb_pm` is a hardware billboard with a direction and a "width", where width is the omni share.
No street-light type exposes flash parameters, so the effects below are driven by per-instance datarefs.
- **Aimed lamps.** Every light faces up. What an aircraft sees is the lamp head and the lit road from
  above.
  - LED full-cutoff heads use width 0.25: bright from above, faint near the horizon.
  - Sodium drop-lens heads use width 0.70: more glare sideways.
  - Merged lights interpolate by warmth.
  - Nothing to measure (no extra lights, no runtime work), but it must be checked by eye: the strength
    of X-Plane's directional falloff is not documented.
- **Late night (00:30–05:00 local), on `lumengrid/spike/night`:**
  - **Switch-off (part-night lighting).** A regional share of small-street lamps (< 20,000 cd) is
    switched off. Rough figures: France 35%, UK 15%, Germany/Benelux 15%, Scandinavia 5%.
  - **Dimming.** A regional share of LED lamps is written twice, at full intensity and at 50%, and the
    two copies swap at night. Rough figures: UK 50%, Scandinavia 35%, Germany/Benelux 30%, France 20%,
    Australia/NZ 10%.
  - Elsewhere, nothing changes. The figures are rough estimates.
- **Failing lamps.** About 1/300 sodium and 1/1000 LED single lamps (band 0, within 2.5 km) cycle off for
  30% of a 40 s cycle, each with its own phase.
  - The plugin steps `lumengrid/spike/flicker` every 2 s and re-sends values only to instances whose
    object holds a flickering lamp.
- **Cost to measure.** The dimmed copies add stored lights in the regions that dim. Whether hidden
  lights cost X-Plane CPU is not known yet.
- **Result (0.17.1).** The user saw far lamps fade from 2,000 m: "went backwards". X-Plane's directional
  falloff is much stronger than "width = omni share" suggests, and most of a city is seen at a shallow
  angle. Aiming is off again; the other three effects stay.
