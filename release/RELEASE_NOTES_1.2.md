> [!WARNING]
> **100% vibe coded by Claude.** Every line was written and optimized by Claude (Anthropic) from plain-English requests and screenshots. Tested in the sim by saantiqz.

> [!TIP]
> ## ⭐ Recommended: use with Bay's Lighting Mod v2
> LumenGrid adds the street lights; Bay's Lighting Mod v2 sets how every light in X-Plane looks. LumenGrid also works on its own and with other lighting mods. Bay's mod is a separate add-on by its own author.
>
> **Optional:** YALP (paid add-on) for extra glow around the lights.

## LumenGrid 1.2: tester fixes and new options

Thanks to everyone who sent logs, screenshots and reports.

**Downloads**
- `LumenGrid-1.2.zip`: Windows
- `LumenGrid-1.2-mac.zip`: Mac (Apple Silicon and Intel). First Mac build, not tested in the sim yet: please report problems. If macOS blocks it, run `xattr -dr com.apple.quarantine "X-Plane 12/Resources/plugins/LumenGrid"` in Terminal.
- `LumenGrid-1.2-linux.zip`: Linux. First Linux build, not tested in the sim yet: please report problems.

**More realistic lights everywhere** (sources for every value: `docs/05-real-world-sources.md` on GitHub)
- **Real lamp mixes per country**: how much is still orange sodium and how much is LED now comes from published counts (USA, UK, Italy, Spain, Brazil, Japan, Australia, Gulf and more). New areas of their own: Montreal (all warm 3000 K LED), Buenos Aires, Singapore, Moscow, South Korea, Japan. A new warm 2700 K LED colour (France's warm conversions, LA County).
- **Old towns have heritage lanterns**: in about 40 historic centres (Paris, Rome, Prague, Amsterdam, Boston's Beacon Hill, New Orleans' French Quarter...) a third of the side-street lamps are low, warm and softer.
- **Japan's streets** get its typical security lights: closer together, dimmer, cool white.
- **Corner lamps at junctions** where lit main roads meet.
- **USA and Canada: roads between towns are dark by default**, like in Europe (US highways are lit by need: interchanges yes, open country no). Junction masts stay. Turn it back on in Settings → "Motorways/country roads between towns".
- **Late night by town, not by lamp**: in France, the UK and Germany whole districts switch off or go every-other-lamp after 00:30, like councils really do it. Big cities stay lit. Belgian (Wallonia) and Dutch motorway lights go off at night.
- **Car parks along main roads**: half as many in Europe and Japan as in the Americas (US cities give off about 3x the light per person).
- **Smooth brightness with distance**: no more brighter ring at 25 km. The horizon is a softer glow instead of big white dots.
- **Invisible hand-off at 750 m**: up close our lamps copy the size and colour of X-Plane's own lamp at the same spot (read from X-Plane's lights.txt, never changed), then blend into the regional look by ~7 km.
- **No big dots in the air**: three or four lamps close together no longer turn into one big blob.
- Junction high masts are 40 m tall (real ones are 38-53 m).

**New**
- **(i) info icons** next to every slider, checkbox and option: hover or click for a plain explanation.
- **Lamp colour** slider: from old orange sodium to white LED. The middle keeps the real mix for each region.
- **VR preset**: softer, smaller dots, 120 km, less traffic and houses. Also two new presets: all orange sodium, all white LED.
- **Loading progress** in the settings window: how many areas are ready, how many lights are shown, and how far lights are drawn right now.
- **No lights near chosen airports**: type airport codes (e.g. `EGLL KJFK:8`) for airports whose scenery already has its own street lights.
- **Commands** for keys and joystick buttons: brightness up/down, next/previous preset (the name shows on screen, also in VR), bug report.
- **Make bug report**: one file with versions, settings and LumenGrid's lines from Log.txt. Nothing is sent; you decide what to share.
- **FPS guard**: pick a frame rate. If you stay below it, LumenGrid draws less far (down to 40 km) and grows back when FPS recovers. Off by default.
- **Dimmer at high altitude**: lights get softer as you climb, so cities don't look like a glowing carpet from cruise. Off by default.
- **Late-night switch-off** can now be turned off (on by default as before).
- **Quality** setting (Low / Medium / High / Ultra). High (default) looks as 1.1.1. Medium and Low merge far lights that overlap on screen into one, so X-Plane has fewer to draw (for slower PCs: far lights shift a little when you turn or zoom). Ultra draws more lights than 1.1.1, for strong PCs.
- **Lamp cache**: placed lamps are saved in `LumenGrid/cache` (up to 1.5 GB, oldest removed first). Flying over an area again loads it about 10x faster. It's rebuilt by itself when your scenery or settings change. The airport list is cached too (faster start).

**Fixed**
- **Settings window not opening** on some setups (seen on a networked visuals PC): the window now opens on the monitor you clicked from, is moved back on screen if it ever ends up off it, and every step is written to Log.txt. If it still can't show, a plain window opens instead. New: Plugins → LumenGrid → **Reload settings file** (and the command `lumengrid/reload_settings`) to use `LumenGrid_prefs.txt` directly; README.txt explains the lines.
- **Distance slider ignored at altitude**: lights now stop at your distance at any height (before, big far blocks were drawn whole, up to ~100 km past it, and settings under 50 km didn't work). Scenery is loaded only 15 km past your distance. The maximum is now 300 km (was 650 km), which also means far less loading at cruise.
- **Very long loading at big airports (EDDF, EDDS)**: the loading screen now waits only for the lights within 40 km, at most 25 s; the rest streams in while you fly. LumenGrid no longer freezes the sim when X-Plane loads more scenery during a flight. Tiles are read by two threads instead of one.
- **Street lights on open water**: simHeaven X-World ship routes were read as roads (ships drive on them like cars). They are skipped now. Also no lights on open water from your base mesh (orthos included) or on tiles with no land at all.
- **Lights popping in block by block at altitude**: new areas fade in over about 1.5 s, scenery is read ahead along your flight path, and the faster loading above helps too.
- **Fewer lights in European towns**: the "dark between towns" rule only looked at one scenery pack at a time, so towns split across packs (e.g. simHeaven roads + Global Scenery) looked like countryside. Villages and town edges keep their lamps now (about +19 % lights around Frankfurt, all of it in towns).
- **No street lights on airport ground**: runways, aprons and the airport area from apt.dat (your custom airports first) stay free of LumenGrid lights.
- **Softer defaults**: brightness 80 %, traffic 70 %, house lights 70 %. Your saved settings are kept; pick the "Default" preset to get the new ones.
- Settings file: written safely (no half-written file after a crash), broken values ignored.
- **Short freezes (up to 1.7 s) while flying** when new areas came in: LumenGrid now times every call it makes to X-Plane's object system, stops for the frame when X-Plane is busy, and a reloaded area takes over in small steps instead of all at once.
- The benchmark is no longer in the menu (it moved your aircraft). Testers can still run it with the commands `lumengrid/benchmark` and `lumengrid/benchmark_suite`. It no longer empties your lamp cache.

**Faster**
- **Fewer lights for X-Plane to draw** at Medium and Low quality (above), most in dense cities seen from low: New York about half the lights.
- **No grids of big dots while loading**: an area stays dark until its own lights are in, then fades in.
- **No line where the city gets less detailed**: far merged lights are a bit brighter so they match the near ones, and the change of detail is spread out instead of a straight line. New slider **Far lights brightness match** to tune it.
- **Nothing drawn in daylight**: the lights are taken down after dawn and put back before dusk (before, hidden lights still cost ~2.7 ms per frame by day).
- **Less work per frame**: far areas are checked less often, and nothing scans every light any more.
- **No blink** when a setting changes: the new lights appear before the old ones go.
- **Half the RAM for lamp data**: each light is stored in 16 bytes instead of 32.

**Measured** (i5-10400F, RX 9060 XT, 1080p; time LumenGrid adds to each frame, 1.2 before → after these changes, Medium quality):

| Scene | Before | After |
|---|---|---|
| New York, RWY 04 approach, night | +13.3 ms | +6.1 ms |
| Frankfurt approach, night | +8.7 ms | +6.1 ms |
| Los Angeles, 2,000 m, night | +11.4 ms | +10.5 ms |
| FL350 over Germany, night | +5.7 ms | +4.8 ms |
| Frankfurt approach, day | +2.7 ms | ~0 ms |

High (default) keeps the 1.1.1 picture; its gain is the daytime one and the lighter per-frame work.

**Install:** replace the old `LumenGrid` folder in `X-Plane 12/Resources/plugins/` with the new one. Keep your `LumenGrid_prefs.txt` and presets if you like. The lamp cache rebuilds itself once (the placement changed), so the first flight over each area loads at the old speed.

Built and optimized by Claude (Anthropic), tested by saantiqz.
