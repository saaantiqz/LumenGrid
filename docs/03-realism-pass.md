# Realism pass against real night photos (2026-12-15)

## How LumenGrid draws light (what a realism change can touch)
- `src/lamps/placer.cpp`: places lamps along DSF road chains using X-Plane's own .net lamp rules; picks colour per lamp
  from `region_mix()` (sodium / LED 3000 K / LED 4000 K / cool LED shares, by region box, in ~2 km patches).
- `src/spike/spike_stream.cpp`: brightness per road kind (`kKindCd`: side street 14.5k, arterial 30k, highway 43.5k cd),
  10 distance bands, merging far lamps into cells.
- `src/spike/lamp_obj.cpp`: writes OBJ `LIGHT_PARAM spot_params_bb_pm` lights (colours `kColorLin`), night dim/off/flicker.
- X-Plane renders the lights. Exposure, tonemapping, bloom, haze and atmosphere belong to X-Plane's renderer; a plugin
  can't change them without injecting into Vulkan, which the project rules forbid. So realism levers are: where lamps
  are, how bright, what colour, and night behaviour.

## Reference photos inspected (8, all opened)
1. New York (Queens to Manhattan, low): white LED dominant, avenues as bright lines, parks/water dark.
2. Las Vegas (stock photo, high): orange arterial mile-grid over whiter neighbourhoods; the Strip far brighter (signage).
3. New York (Manhattan, higher, hazy): mostly white, darker gaps between, few orange spots.
4. Tokyo (Tokyo Tower, low): white/neutral dominant, orange expressway ribbon, building light dominates.
5. Tokyo Bay (cruise): neutral-white fabric with orange expressways and arterials, sea and rivers black.
6. London (Thames, mid altitude, date unknown): orange outer boroughs, white centre and east; colour changes in
   borough-sized patches with sharp edges; parks black.
7. London (City/Southwark, low): white dominant, dim, dark streets between bright corridors.
8. London west at dusk (iStock, ~2016): orange motorways and arterials, sparse lights between.

Common to all: road hierarchy is visible (arterials and highways brighter and more continuous); water and parks stay
black; highways keep sodium longer than side streets. Already modelled: hierarchy brightness, road-only placement,
highway > arterial > residential sodium share.

## Changes made
- New York highways 50 % -> 25 % sodium (photos 1 and 3 show white expressways; the NYC LED programme covered them).
- Japan/Korea highways 40 % -> 60 % sodium (photos 4 and 5: orange expressway ribbons through white neighbourhoods).
- Test: every region keeps highway sodium share >= residential (cities convert side streets first).
- Build and 4/4 tests pass.

## Not changed, and why
- London: photos 6 and 8 look more orange than the current table, but both are dated (8 is ~2016) and borough
  LED programmes since then are documented. Kept the table; revisit with a recent photo.
- Building, signage and stadium light (Vegas Strip, Tokyo centre, sports fields) is not street lighting; X-Plane's
  autogen draws buildings. Out of scope.
- Colour patch size: London shows borough-scale patches (5-7 km) vs our 2 km; small visual effect, left as is.

## Not verified
- No sim captures of this build yet. Needed: night at KLGA/Manhattan and RJTT/Tokyo, approach and ~10 km, with
  Lamps ON vs OFF, to compare with photos 1, 3, 4, 5.
- Performance: colour shares don't change lamp count, so frame time should be unchanged; benchmark to confirm.

## 1.1.0 changes (2026-12-18)
- All street lamps 35 % dimmer (user screenshot read as a glowing sheet; photos show points with dark gaps).
  Night switch-off threshold scaled to match (still side streets only).
- Far traffic streams on lit highways (25-75 m gaps) and arterials (60-180 m): one carriageway headlights
  (warm white, 3600 cd per point = a few cars), the other tail lights (red, 1400 cd), busy/quiet stretches by
  3 km noise. Tail lights never flicker or switch off.
- Commercial lots on arterials: clusters of 3-7 floodlights (16000 cd) set 30-65 m back, ~1 per 1-3 km.
- Both are far-only (`far_only` flag): left out of the nearest band (< 2.5 km), where X-Plane draws its own cars
  and buildings. Kinds 3-5 in `placer.h`; colours 4/5 in `lamp_color()`.
- Not verified in the sim; light count goes up (more on highways), benchmark needed.
- Photo tuning (Google Images, ~20 aerial night photos of LA and European cities): side streets 9400 -> 7500 cd
  (dim sparse fill vs bright arterial lines), commercial lots 16000 -> 20000 cd (brightest patches in photos).
- Worldwide photo survey (Google Images, ~16 cities: LA, NYC, Las Vegas, Tokyo, London, Paris, Madrid, Moscow,
  Berlin, Istanbul, Dubai, Delhi, Cairo, Sao Paulo, Mexico City, Sydney, Shanghai). Region table changes:
  new Iberia box (more sodium, Madrid golden), France 0.45->0.50 sodium, Dubai highways 0.30->0.55, new Egypt box
  (Cairo mostly white), new Mexico City and Sao Paulo boxes (mostly white LED), China 0.35/0.60->0.45/0.70,
  Australia highways 0.50->0.65. Confirmed as is: Tokyo, London, Moscow/Istanbul, Berlin, Delhi.
  Caveat: stock photos can be several years old (before LED conversions), so ambiguous cases were left alone.

## 1.1.0 second pass: "everything that is missing" (2026-12-18)
- Real roads detected by CAR lanes in the .net (not rails/power lines); road class from lane count when the
  network's lamp models don't say (simHeaven nets have no X-Plane highway lamps): 4+ lanes main road, 6+ motorway.
- Built-up test: road km per ~450 m cell >= 2.5. Only there: lamps on unlit roads (100-180 m apart, 7 m,
  drawn from 750 m like other lamps) and far house/window light (warm 2700 K, 300-650 m apart, 3500 cd).
- Motorway junction high masts: 3 x 45000 cd at 25 m, at most one group per 800 m cell, 25 % of cells.
- Light classes (lamp / traffic / house) kept apart in merge cells under 100 m; late at night 65 % of traffic
  and 50 % of house light go, everywhere. Beyond 100 m cells all classes merge (saves lights).
- Far loading: tiles read and built out to horizon + 30 km + max(40 km, 25 % of horizon); cells past the
  visible radius get their farthest band prepared but not drawn, so cruise sees no blocks popping in.
- Fade near the ground (menu, saved in LumenGrid_prefs.txt, off by default): below 1,500 ft AGL our lamps
  thin to 30 % at the ground via the dusk groups. Commands lumengrid/toggle, lumengrid/fade_low_toggle.
- Not done: moving traffic. Animated lights either jerk on every wrap (irregular spacing) or need per-light
  animation in X-Plane (CPU cost per light); not worth it against the performance goal.
- Counts (roads_tool, 25 km radius): LA 508k -> 834k lights (233k far-only extras, +93k unlit-road lamps);
  Frame cost must be benchmarked in the sim.
