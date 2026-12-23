# LumenGrid 2.0

**Far cities, done again from scratch**
- Every far light is now a real lamp on a real street. You see streets as lines with dark gaps between them, all the way out: small streets blend together first, then main roads, then highways.
- No more grids, wavy columns, layers or big dots.
- Highways have their lamps and can be followed without a break.
- Brightness and colour change smoothly with distance, also where X-Plane's own lamps end.
- Seen from high up, streets keep their glow over the whole city: it no longer stops at a line about 14 km away, also while the camera moves or zooms.
- Lamps on hills stand exactly on the ground. Before, some hung several metres in the air or were hidden in the slope.
- Main roads and highways are brighter than small streets far away, as in real life.
- Lights no longer change in whole squares while you fly: the new ones come in lamp by lamp.
- Moving an outside camera no longer makes the city load again piece by piece: the lights around your aircraft are made for the whole round the camera can fly, so they stay as they are.
- The Quality setting now sets how many far streets are drawn.

The saved lights are rebuilt once, so the first flight over each area loads slower. Settings and presets stay.

**New settings window**
- A modern dark window with seven pages, LumenGrid's own icon, the Montserrat font and a warm street-lamp glow. About, the update notice and the messages on the screen match it.
- Click a value to type an exact number, double-click a slider for its default, and change the size of the window. It remembers its place.
- Your presets are one click away on the left. Preset names can have accents. The active preset is marked, and "Modified" shows when you changed something after loading it.
- Colour page: an example town shows what the lamp colour does.
- Airport codes that are not in your scenery are shown in red.
- Uses X-Plane 12.4.4's own drawing when it is there, OpenGL in older versions. If the new window cannot start, the old one opens by itself and Log.txt says why.

**Fixed**
- "Lit" and "Dark" for motorways and roads between towns were swapped in the settings window since 1.1.1: "Lit" made them dark. If you use one of them, check it on the Regions page. "Auto" was right.

**Kept**
- All settings, presets, shared preset files and commands from older versions.
