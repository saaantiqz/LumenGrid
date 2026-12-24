<p align="center"><img src="https://raw.githubusercontent.com/saaantiqz/LumenGrid/main/docs/2.0-pictures/banner.jpg" alt="LumenGrid: street lights to the horizon" width="100%"></p>

<p align="center"><b>LumenGrid 2.0</b><br>Far cities made of real streets, lights that stay put, and a new settings window.<br>Free for X-Plane 12 on Windows, Mac and Linux.</p>

> [!WARNING]
> **100% vibe coded by Claude.** Every line was written and optimized by Claude (Anthropic) from plain-English requests and screenshots.

## Download

| System | File |
|---|---|
| **Windows** | `LumenGrid-2.0-windows.zip` |
| **Mac** (Apple Silicon and Intel) | `LumenGrid-2.0-mac.zip` |
| **Linux** | `LumenGrid-2.0-linux.zip` |

**Install:** copy the `LumenGrid` folder into `X-Plane 12/Resources/plugins/`, over the old one if you have it. Your settings and presets stay. On a Mac, choose **Merge**: Replace deletes them.

If macOS blocks the plugin, run this in Terminal:
```
xattr -dr com.apple.quarantine "X-Plane 12/Resources/plugins/LumenGrid"
```

> [!NOTE]
> The saved lights are rebuilt once, so the first flight over each area loads slower.
> 2.0 was flown on Windows. The Mac and Linux versions, and VR, haven't been tested in the sim yet, so please report how they run.

<p align="center"><img src="https://raw.githubusercontent.com/saaantiqz/LumenGrid/main/docs/2.0-pictures/off-and-on.jpg" alt="The same city, with LumenGrid off and on" width="100%"></p>

## Far cities, done again from scratch

- Every far light is now a real lamp on a real street. You see streets as lines with dark gaps between them, all the way out: small streets blend together first, then main roads, then highways.
- No more grids, wavy columns, layers or big dots.
- Highways have their lamps and can be followed without a break.
- Brightness and colour change smoothly with distance, also where X-Plane's own lamps end.
- Seen from high up, streets keep their glow over the whole city: it no longer stops at a line about 14 km away, also while the camera moves or zooms.
- Lamps on hills stand exactly on the ground. Before, some hung several metres in the air or were hidden in the slope.
- Main roads and highways are brighter than small streets far away, as in real life.
- Lights no longer change in whole squares while you fly: the new ones come in lamp by lamp.
- With an outside view the lights are fixed: moving the camera loads nothing again. New lights only load as your aircraft flies on, when you zoom in far, or when the camera goes very high, very low or far away from it.
- The Quality setting now sets how many far streets are drawn.

<p align="center"><img src="https://raw.githubusercontent.com/saaantiqz/LumenGrid/main/docs/2.0-pictures/settings.jpg" alt="The new settings window" width="100%"></p>

## New settings window

- A modern dark window with seven pages, LumenGrid's own icon, the Montserrat font and a warm street-lamp glow. About, the update notice and the messages on the screen match it.
- Click a value to type an exact number, double-click a slider for its default, and change the size of the window. It remembers its place.
- Your presets are one click away on the left. Preset names can have accents. The active preset is marked, and "Modified" shows when you changed something after loading it.
- Colour page: an example town shows what the lamp colour does.
- Airport codes that are not in your scenery are shown in red.
- Uses X-Plane 12.4.4's own drawing when it is there, OpenGL in older versions. If the new window cannot start, the old one opens by itself and Log.txt says why.

<p align="center"><img src="https://raw.githubusercontent.com/saaantiqz/LumenGrid/main/docs/2.0-pictures/freeways.jpg" alt="Follow a freeway across the city" width="100%"></p>

## Less work for X-Plane

- Lights that fall on the same pixels of your screen are drawn once, by one real lamp. The number stays the same while the camera moves, and follows your screen size and zoom.
- Moving an outside camera costs hardly more than keeping it still, and the city keeps its look when you stop.
- With a drawing distance set by hand, streets at its edge no longer switch off as soon as the camera moves back a little.
- Lights behind hills are not drawn. On the ground at an airport, lamps you cannot see are left out one by one.
- Medium and Low are clearly lighter than High and still show real streets.
- Fewer small freezes: nothing is changed while X-Plane loads scenery, and the work is spread over more frames.
- With the camera still, LumenGrid writes no files and changes nothing. By day it costs next to nothing.
- Uses less memory; saved lights of older versions are cleaned up.

## Fixed

- "Lit" and "Dark" for motorways and roads between towns were swapped in the settings window since 1.1.1: "Lit" made them dark. If you use one of them, check it on the Regions page. "Auto" was right.
- **Bug report**: the file could include a line of text from another add-on. It now only takes LumenGrid's own lines, X-Plane's lines about it and your system info, and hides email addresses and your user folder. If you posted a report made with 1.2, have a quick look through it.
- **Lights at the wrong height far away**: with some scenery (simHeaven landmarks, for example around Cologne, Düsseldorf and Frankfurt) far lights were placed at sea level instead of on the ground.
- **Lights on airports**: 15 of X-Plane's default airports (Frankfurt, Denver, Baghdad, Orange County...) were missing part of their "no street lights here" area.
- **FPS guard**: with an FPS cap or vsync, the distance could get stuck short after a few FPS drops. It now grows back step by step.
- **Short freezes** when big areas loaded.
- **Daylight**: some lights were never really taken down by day. Now they all are.
- **Constant reloading**: light files just past the drawn distance were loaded and dropped over and over for the whole flight.
- **Lights showing up in the wrong place**: a file that finished loading late could end up on another area (rare).
- **Dimmer at high altitude**: no longer dims the lights while you're parked at a high airport.
- **Lamps OFF**: changing settings with the lamps off no longer takes 2 minutes to finish.

## Kept

- All settings, presets, shared preset files and commands from older versions.

<p align="center"><img src="https://raw.githubusercontent.com/saaantiqz/LumenGrid/main/docs/2.0-pictures/free.jpg" alt="Free and open source, never changes X-Plane files" width="100%"></p>

> [!TIP]
> **Recommended:** use it with Bay's Lighting Mod v2 (a separate add-on by its own author). **Optional:** YALP (paid add-on) for extra glow around the lights. The pictures show LumenGrid with both, so it may look different on your PC.

> [!NOTE]
> **LumenGrid is on Discord.** Get help, share your night screenshots and hear about new versions first. [Join the server](https://discord.gg/2kNsJ7TdMa)

<p align="center">Built and optimized by Claude (Anthropic) · Tested by saantiqz<br>GPL v3 · X-Plane by Laminar Research. Contains no X-Plane files.</p>
