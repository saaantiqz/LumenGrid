<p align="center"><img src="https://raw.githubusercontent.com/saaantiqz/LumenGrid/main/docs/2.0-pictures/banner.jpg" alt="LumenGrid: street lights to the horizon" width="100%"></p>

<p align="center"><b>LumenGrid 2.1</b><br>Far lights that stay put, a cleaner horizon, and less work for your PC.<br>Free for X-Plane 12 on Windows, Mac and Linux.</p>

> [!WARNING]
> **100% vibe coded by Claude.** Every line was written and optimized by Claude (Anthropic) from plain-English requests and screenshots.

## Download

| System | File |
|---|---|
| **Windows** | `LumenGrid-2.1-windows.zip` |
| **Mac** (Apple Silicon and Intel) | `LumenGrid-2.1-mac.zip` |
| **Linux** | `LumenGrid-2.1-linux.zip` |

**Install:** copy the `LumenGrid` folder into `X-Plane 12/Resources/plugins/`, over the old one. Your settings and presets stay. On a Mac, choose **Merge**: Replace deletes them.

If macOS blocks the plugin, run this in Terminal:
```
xattr -dr com.apple.quarantine "X-Plane 12/Resources/plugins/LumenGrid"
```

> [!NOTE]
> The first flight over each area can load slower, because the saved lights are rebuilt once.
> 2.1 was flown on Windows. The Mac and Linux versions, and VR, haven't been tested in the sim, so please report how they run.

## Lights that stay put

- Turning the outside camera around your aircraft reloads far fewer lights: 4 to 12 times fewer patches of the city change in our Los Angeles tests.
- Dragging the replay slider no longer makes blocks of far lights flash brighter and dimmer for seconds. What you see stays until the new lights are ready.

## A cleaner horizon

- No more square boxes cut out of the far city from high up.
- No more white band at the horizon when you look across a big city from low down.
- Cities more than about 50 km away no longer go dark when the outside camera is far from the aircraft.
- Far cities look closer to real night photos: dimmer side streets, brighter avenues, and orange and white lamps mixed one by one instead of in blocks.
- Less glow in wide views.

## Less work for your PC

- Lights that don't need to change are left alone, so LumenGrid does less every frame.
- It uses less memory.
- X-Plane no longer stands still for about a second at startup while old light files are deleted.

## Also

- LumenGrid invites you to its Discord once. It's a one-time message and never comes back.
- All settings, presets and shared preset files from older versions still work.

> [!TIP]
> **Recommended:** use it with Bay's Lighting Mod v2 (a separate add-on by its own author). **Optional:** YALP (paid add-on) for extra glow around the lights.

> [!NOTE]
> **LumenGrid is on Discord.** Get help, share your night screenshots and hear about new versions first. [Join the server](https://discord.gg/2kNsJ7TdMa)

<p align="center">Built and optimized by Claude (Anthropic) · Tested by saantiqz<br>GPL v3 · X-Plane by Laminar Research. Contains no X-Plane files.</p>
