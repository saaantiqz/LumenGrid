LumenGrid 1.2.1
Street lights for every city in X-Plane 12, from up close to the horizon.
Built and optimized by Claude (Anthropic). Tested by saantiqz.

========================================================================
  RECOMMENDED: use with BAY'S LIGHTING MOD V2
  LumenGrid adds the street lights; Bay's Lighting Mod v2 sets how every
  light in X-Plane looks. Together they give the most realistic night we
  have tested. LumenGrid also works on its own and with other lighting
  mods. Bay's mod is a separate add-on by its own author.

  OPTIONAL: YALP (paid add-on) for extra glow around the lights.
========================================================================

NOTE: LumenGrid was completely vibe coded by Claude. Every line of code was
written by Claude (Anthropic) from plain-English requests; a human tested it.


WHAT IT DOES
------------
X-Plane draws street lamps only near you. LumenGrid adds the rest: lamps along
the real roads of every city, out to the horizon. A city at night looks like a
city from the air, not a small lit patch in the dark.

- Works worldwide, with no extra downloads. It reads the roads from the scenery
  you already have, including X-Plane's Global Scenery.
- X-Plane's own lamps stay up close, so you keep their road lighting and glow.
  LumenGrid takes over where they fade out.
- Regional lamp colours: the real mix of orange sodium lamps and white LEDs for
  each region, based on published conversion figures (e.g. London mostly LED,
  Germany and France still partly sodium).
- Far traffic: streams of headlights and red tail lights on motorways and
  main roads, out where X-Plane's own cars stop.
- Roadside car parks and petrol stations, and high-mast lighting at
  motorway junctions.
- Built-up areas (suburbs, villages) get lamps even on roads X-Plane leaves
  unlit, plus far house and window light. The countryside stays dark.
- In Europe, the USA and Canada, motorways and roads between towns stay dark
  (as they really are; junctions keep their masts), so you see lit towns and
  black countryside. Changeable in Settings.
- Historic old towns (Paris, Rome, Prague, Boston...) have warm heritage
  lanterns; Japan's streets have its dim, close security lights; lit main
  road junctions get corner lamps.
- Up close (750 m) LumenGrid's lamps take over from X-Plane's own with the
  same size and colour, then blend into the regional look by ~7 km.
- Lamps switch on gradually at dusk.
- Late at night (00:30-05:00 local), where it is the real practice, whole
  districts switch off or go every-other-lamp (France, UK, Germany; big cities
  stay lit), some LEDs dim (UK, Scandinavia...), and Belgian (Wallonia) and
  Dutch motorway lights go off.
- Late at night most traffic and about half of the house light go dark.
- A few failing lamps flicker on and off, and a few are burned out.
- No lights on open water or on airport ground (runways, aprons): LumenGrid
  reads the water from your base mesh (orthos too) and the airports from
  apt.dat, and skips ship routes (e.g. simHeaven X-World ships).
- The lamps within 40 km load during X-Plane's loading screen (at most
  25 s more), the rest streams in while you fly and fades in.
- Ground lights only: no sky glow or cloud lighting. Works alongside YALP,
  ToLiss Photon and other lighting add-ons.


REQUIREMENTS
------------
- X-Plane 12 (Vulkan), Windows 64-bit
- Nothing else to install


INSTALL
-------
1. Copy the "LumenGrid" folder into:
      X-Plane 12\Resources\plugins\
   so you end up with:
      X-Plane 12\Resources\plugins\LumenGrid\win_x64\LumenGrid.xpl
2. Start X-Plane.

LumenGrid changes nothing in X-Plane's own files, the registry or Windows.
It writes temporary lamp files inside its own folder (LumenGrid\generated)
and deletes them when you fly away.

To uninstall, delete the LumenGrid folder.


MAC AND LINUX
-------------
The same LumenGrid folder works on Windows, Mac (Apple Silicon and Intel)
and Linux; X-Plane picks the right file itself.
Mac, first start: macOS may block the plugin because it is not signed with
a paid Apple certificate. If X-Plane says it could not load LumenGrid, open
System Settings > Privacy & Security and press "Allow Anyway" for
LumenGrid.xpl, then restart X-Plane. Or, once, in Terminal:
  xattr -dr com.apple.quarantine "<X-Plane 12>/Resources/plugins/LumenGrid"


IN THE SIM
----------
Plugins > LumenGrid:
- Lamps: ON / OFF          turn the extra lamps on or off at any time
- Settings and presets...  opens the settings window (below)
- Reload settings file     reads LumenGrid_prefs.txt again (see below)
- Make bug report          writes LumenGrid_bug_report.txt in the LumenGrid
                           folder (versions, settings, LumenGrid's lines from
                           Log.txt) and opens the folder. Read it, then send
                           it with your report. Nothing is sent by itself.
- Check for updates        asks GitHub for a newer version; when there is
                           one, this item opens the download page
- About LumenGrid          what the plugin does, and credits

UPDATES
When X-Plane starts, LumenGrid asks GitHub once whether a newer version is
out, and shows a small notice if there is one (Open download page / Later /
Skip this version). Nothing about you or your PC is sent. Turn it off in
the settings window (Overview, "Check for a new version at start").

SETTINGS WINDOW
Seven pages: Overview, Lights, Colour, Performance, Regions, Night, Presets.
Changes apply on their own about a second after you stop moving a slider.
Click a value to type an exact number. Double-click a slider to go back to
its default. The mouse wheel moves the slider you point at. Point at (i) for
help. Drag the window by its top, resize it by its edges; it remembers its
place. The ... menu next to the name has About, Make bug report, Reload
settings file, Check for updates and "Open in its own window".
- Brightness / dot size    25-200 %. Lower = smaller, sharper dots
- Lamp colour              middle = the real mix for each region; left =
                           more old orange sodium, right = more white LED
- Distance                 20-300 km, or all the way right = to the horizon
                           (at most 300 km). Lights stop at this distance at
                           any height; lower it if your FPS drops at cruise
- FPS guard                pick a frame rate (15-120, all the way left =
                           off). When your FPS stays below it, LumenGrid
                           draws less far (down to 40 km) and grows back
                           step by step while your FPS holds (also with
                           an FPS cap or vsync). Good for VR
- Quality                  How many streets of far cities are drawn. High
                           (default): every street you could tell apart.
                           Medium / Low: fewer small streets far away, for
                           slower PCs. Ultra: more, for strong PCs
- Far lights brightness match  0-0.60 (default 0.25): far away not every lamp
                           is drawn; the ones that are carry some of the
                           light of the others. Raise it if far cities look
                           too dark, lower it if they look too bright
- Highway traffic, House lights, Car parks and junction masts: 0-200 %
- Dimmer at high altitude  0-70 %: lights get a bit softer as you climb
                           (in steps at 2,000 / 4,500 / 7,000 m), never on
                           the ground, also at high airports. Off = 0
- Motorways / Roads between towns: Auto (dark in Europe, USA, Canada), Lit
                           or Dark
- Fade near the ground     thins LumenGrid's lights below 1,500 ft so
                           runway lights stand out on final
- Late night               00:30-05:00 local: some streets go dark or dim
                           where towns do that. Switch it off to keep all on
- No LumenGrid lights near: airport codes, e.g. "EGLL KJFK:8" (km around
                           the airport, 5 if left out), then press Add. A code
                           that is not in your scenery is shown in red. For
                           airports whose scenery has its own street lights
Overview shows how loading is going (areas ready, lights shown) and how far
lights are drawn right now.
Presets: press Load, or pick one on the left or on Overview. Save your own
with a name: it becomes a file in LumenGrid\presets\ that you can share. To
import one, drop the file in that folder (Open folder) and press Rescan.
"Copy to share" and "Paste" share settings as text, e.g. in a Discord or
forum message. Presets don't change your FPS guard or airport list. Built
in: "VR" (softer, smaller dots, 120 km, a bit less traffic and houses),
"Classic orange sodium everywhere" and "Modern white LED everywhere".
The window's own place and size are kept in LumenGrid_window.txt.
Defaults (1.2): brightness 80 %, traffic 70 %, house lights 70 %, roads
between towns by region. Pick "Default" in the presets to get them back.

IF THE SETTINGS WINDOW DOES NOT OPEN
(seen on one networked visuals PC.) Log.txt shows "LumenGrid: stream:
settings:" and "window:" lines that say why. If the new window cannot
start, the old settings window opens by itself. Either way you can use the settings file:
  X-Plane 12/Resources/plugins/LumenGrid/LumenGrid_prefs.txt
Edit it with a text editor (Notepad), save, then choose Plugins >
LumenGrid > Reload settings file (or bind lumengrid/reload_settings).
It is also read at every start. Lines (missing lines keep the default):
  brightness 0.80      0.25 - 2
  range_km 0           0 = to the horizon, or 20 - 299 (km)
  traffic 0.70         0 - 2      houses 0.70      0 - 2
  extras 1.00          0 - 2      (car parks and junction masts)
  motorway -1          -1 auto, 1 lit, 0 dark   (between towns)
  country -1           -1 auto, 1 lit, 0 dark   (between towns)
  fade_low 0           1 = fade near the ground
  lamp_color 0.00      -1 all orange ... 0 real mix ... 1 all white
  high_alt_dim 0.00    0 - 0.7    (dimmer at high altitude)
  late_night 1         0 = all lamps stay on all night
  fps_target 0         0 = FPS guard off, or 15 - 120
  quality 2            0 Low, 1 Medium, 2 High, 3 Ultra
  merge_boost 0.25     0 - 0.6    (far lights brightness match)
  off_near -           airports without LumenGrid lights, e.g. EGLL KJFK:8

DAY AND NIGHT
LumenGrid's lights are taken down in daylight (they would be hidden anyway)
and come back before dusk, so they cost nothing by day.

LAMP CACHE
Placed lamps are saved in LumenGrid\cache (at most 1.5 GB; the oldest go
first). Flying over an area again loads it much faster. It is rebuilt on
its own when your scenery, apt.dat files or lamp settings change. You can
delete the folder at any time.

GIVE IT TIME TO LOAD
When a flight starts, LumenGrid loads the lights within 40 km first (at
most 25 s on the loading screen), then fills in the rest in the background,
nearest first, while you fly. New areas fade in. After a
change in the settings (or arriving in a new area) give it some time:
- Brightness, lamp colour, dimmer at altitude: a few seconds.
- Airport list: the lamps around it are placed again (up to a minute).
- Traffic, houses, car parks, roads between towns: the lamps are placed
  again from the roads, which can take up to a minute over a big city.
  Far areas fill in last. The sim stays usable meanwhile.

Commands you can bind to a key or joystick button (Settings > Keyboard):
- lumengrid/toggle            lamps on/off
- lumengrid/fade_low_toggle   fade near the ground on/off
- lumengrid/settings          open the settings window
- lumengrid/reload_settings   read LumenGrid_prefs.txt again
- lumengrid/brightness_up     brighter (+10 %)
- lumengrid/brightness_down   dimmer (-10 %)
- lumengrid/next_preset       load the next preset (name shows on screen,
- lumengrid/previous_preset   also in VR)
- lumengrid/bug_report        make the bug report file
- lumengrid/benchmark         for testers: measures what LumenGrid costs on
                              your PC (75 s, hands off; result in Log.txt)
- lumengrid/benchmark_suite   for testers: MOVES YOUR AIRCRAFT to fixed scenes
                              and measures each (~80 min, hands off; run it
                              again to stop). Results: suite_results.csv


PERFORMANCE
-----------
1.1.0 adds traffic, house light and more lamps in towns (about 60 % more
lights placed over a big city, most of them far away). The
figures below are from 1.0.0; 1.1.0 costs somewhat more.
Measured over Los Angeles at night, 2,000 m, about 260,000 lights in view out
to 190 km (i5-10400F, RX 9060 XT, 1080p):
- LumenGrid's own work: about 0.3 ms per frame
- X-Plane drawing the extra lights: about +10 ms of CPU per frame in clear
  air, less in haze
- RAM: about 300 MB over a big city

How it stays light: far away only the lamps and streets you could tell apart
are drawn (every 2nd, 4th, 8th lamp of a street, and small streets go first),
only what is within your horizon is loaded, and all the heavy
work runs on background threads. Doing the same the simplest way (one big
file, X-Plane choosing the detail) measured about 4x more CPU; giving every
lamp its own glow measured about 30x more.


LICENSE
-------
LumenGrid is free software under the GNU General Public License v3.0 or later.
You may use, share and change it; if you share a changed version, you must
publish its full source under the same license and keep the credits.
Source code: https://github.com/saaantiqz/LumenGrid


CREDITS
-------
Built and optimized by Claude (Anthropic).
Tested by saantiqz.
LumenGrid's own code is original. No files from X-Plane or other add-ons are
copied or modified. The windows also use, with their licences in
THIRD_PARTY_LICENSES.txt:
- Dear ImGui by Omar Cornut (MIT)
- Montserrat font by The Montserrat Project Authors (SIL Open Font License)
- Lucide icons (ISC, some MIT)
