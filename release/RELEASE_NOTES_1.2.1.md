> [!WARNING]
> **100% vibe coded by Claude.** Every line was written and optimized by Claude (Anthropic) from plain-English requests and screenshots.

> [!TIP]
> **Recommended:** use it with Bay's Lighting Mod v2 (a separate add-on by its own author). **Optional:** YALP (paid add-on) for extra glow around the lights.

## LumenGrid 1.2.1: bug fixes

**Downloads**
- `LumenGrid-1.2.1.zip`: Windows
- `LumenGrid-1.2.1-mac.zip`: Mac (Apple Silicon and Intel). If macOS blocks it, run `xattr -dr com.apple.quarantine "X-Plane 12/Resources/plugins/LumenGrid"` in Terminal.
- `LumenGrid-1.2.1-linux.zip`: Linux

The Mac and Linux versions haven't been tested in the sim yet, so please report how they run.

**Fixed**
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

**Install:** copy the new `LumenGrid` folder over the old one in `X-Plane 12/Resources/plugins/`. Your settings and presets stay. On a Mac, choose Merge: Replace deletes them. The saved lights are rebuilt once, so the first flight over each area loads slower.

Built and optimized by Claude (Anthropic), tested by saantiqz.
