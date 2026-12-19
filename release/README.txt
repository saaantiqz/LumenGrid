LumenGrid 1.1.1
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
- In Europe, motorways and roads between towns stay dark (as they really
  are), so you see lit towns and black countryside. Changeable in Settings.
- Lamps switch on gradually at dusk.
- Late at night (00:30-05:00 local), where it is the real practice, some small
  streets go dark (France, UK, Germany...) and some LEDs dim (UK, Scandinavia...).
- Late at night most traffic and about half of the house light go dark.
- A few failing lamps flicker on and off, and a few are burned out.
- Lamps load during X-Plane's loading screen, so a flight starts fully lit.
  The loading screen takes a little longer the first time in a new area
  (Windows may briefly say "Not responding": that is normal, just wait).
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
- Run benchmark            measures what LumenGrid costs on your PC (75 s,
                           hands off); the result is written to Log.txt
- Check for updates        asks GitHub for a newer version; when there is
                           one, this item opens the download page
- About LumenGrid          what the plugin does, and credits

UPDATES
When X-Plane starts, LumenGrid asks GitHub once whether a newer version is
out, and shows a small notice if there is one (Open download page / Later /
Skip this version). Nothing about you or your PC is sent. Turn it off in
the settings window ("Check for a new version when X-Plane starts").

SETTINGS WINDOW
Changes apply on their own about a second after you stop moving a slider.
- Brightness / dot size    25-200 %. Lower = smaller, sharper dots
- Distance                 20-400 km, or all the way right = to the horizon
                           (lower it if your FPS drops at cruise)
- Highway traffic, House lights, Car parks and junction masts: 0-200 %
- Motorways / Roads between towns: Auto (dark in Europe), Lit or Dark
- Fade near the ground     thins LumenGrid's lights below 1,500 ft so
                           runway lights stand out on final
Presets: pick one with < > and press Load preset. Save your own with
"Save current as preset": it becomes a file in LumenGrid\presets\ that you
can share. To import one, drop the file in that folder (Open presets folder)
and press Rescan. "Copy settings" / "Paste settings" share them as text,
e.g. in a Discord or forum message.

GIVE IT TIME TO LOAD
LumenGrid builds the lights in the background, nearest first. After a
change in the settings (or arriving in a new area) give it some time:
- Brightness: a few seconds.
- Traffic, houses, car parks, roads between towns: the lamps are placed
  again from the roads, which can take up to a minute over a big city.
  Far areas fill in last. The sim stays usable meanwhile.

Commands you can bind to a key or joystick button (Settings > Keyboard):
- lumengrid/toggle            lamps on/off
- lumengrid/fade_low_toggle   fade near the ground on/off
- lumengrid/settings          open the settings window


PERFORMANCE
-----------
1.1.0 adds traffic, house light and more lamps in towns (about 60 % more
lights placed over a big city, most of them far away and merged). The
figures below are from 1.0.0; 1.1.0 costs somewhat more.
Measured over Los Angeles at night, 2,000 m, about 260,000 lights in view out
to 190 km (i5-10400F, RX 9060 XT, 1080p):
- LumenGrid's own work: about 0.3 ms per frame
- X-Plane drawing the extra lights: about +10 ms of CPU per frame in clear
  air, less in haze
- RAM: about 300 MB over a big city

How it stays light: lamps far away are merged (one light stands for many
lamps you could not tell apart), detail follows distance in steps chosen by
the plugin, only what is within your horizon is loaded, and all the heavy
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
All code is original. No files from X-Plane or other add-ons are copied or
modified.
