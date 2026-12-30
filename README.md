<img src="assets/icon/lumengrid-app-128.png" width="96" alt="LumenGrid icon">

# LumenGrid

> [!WARNING]
> **100% vibe coded by Claude.** ✨
> Every line of LumenGrid's own code (the plugin, the road reader, its own 7-Zip decoder, the tests, even this README)
> was written and optimized by **Claude (Anthropic)**, from plain-English requests and screenshots.
> No human wrote the code. A human (**saantiqz**) flew it night after night, pointed at what looked wrong
> and said "fix it". Treat it like any community add-on: it has been tested, but not by a team.

> [!TIP]
> ## ⭐ Recommended: use with Bay's Lighting Mod v2
> LumenGrid adds the street lights; **Bay's Lighting Mod v2** sets how every light in X-Plane looks
> (brightness, glow, colour). Together they give the most realistic night we have tested.
> LumenGrid works fine on its own and with other lighting mods too. Bay's mod is a separate add-on by its
> own author, not part of LumenGrid.
>
> **Optional:** YALP (paid add-on) for extra glow around the lights.

Street lights for every city in X-Plane 12, from up close to the horizon.

**Built and optimized by Claude (Anthropic). Tested by saantiqz.**

X-Plane draws street lamps only near the aircraft. LumenGrid adds the rest: lamps along the real roads of
every city, out to the horizon, worldwide and with no extra downloads. It reads the road networks from the
scenery already installed (including Global Scenery), applies X-Plane's own lamp rules, and puts each light
on the head of the lamp model X-Plane would use. Up close it leaves X-Plane's own lamps, with their road
lighting and glow, and takes over where they fade.

Features:
- regional mix of orange sodium and white LED lamps, from published conversion figures
- lamps switching on gradually at dusk
- late-night switch-off and dimming, where that is the real practice
- a few failing and burned-out lamps
- preloading during X-Plane's loading screen, so flights start fully lit
- far traffic, lit towns and suburbs, car parks and junction masts
- motorways and roads between towns dark in Europe, the USA and Canada, as they really are (can be changed)
- a settings window (Plugins → LumenGrid → Settings and presets) with seven pages: brightness, distance, lamp colour,
  traffic, houses and car parks, four quality levels, plus presets you can save, share and import
- an optional FPS guard that draws less far while your FPS is low
- far cities made of real lamps on real streets: small streets blend together first, then main roads, then highways

> **Give it time to load.** Lights are built in the background, nearest first. After a settings change,
> brightness updates in a few seconds; traffic, houses or road changes place the lamps again, which can take
> up to a minute over a big city.

**Download:** [latest release](https://github.com/saaantiqz/LumenGrid/releases/latest).
User documentation: [release/README.txt](release/README.txt).

## Requirements

- X-Plane 12 on Windows, Mac (Apple Silicon or Intel) or Linux, 64-bit. The Mac and Linux versions are new in 1.2
  and have had little testing: please report problems
- To build: CMake 3.24+, a C++17 compiler (MSVC, Clang or GCC), and the X-Plane SDK (XPLM 4.x)

## Building

```powershell
cmake -S . -B build -G Ninja -DXPLANE_SDK="C:/XPlaneSDK" -DXPLANE_ROOT="C:/X-Plane 12"
cmake --build build
ctest --test-dir build
```

The plugin is written to `build/plugins/LumenGrid/win_x64/LumenGrid.xpl` (`mac_x64` on a Mac, `lin_x64` on Linux; GitHub
builds the Linux one, see [build.yml](.github/workflows/build.yml)). With X-Plane closed,
`cmake --build build --target deploy` copies it to `<XPLANE_ROOT>/Resources/plugins/LumenGrid`.
On Windows the C runtime is linked statically: no redistributables are needed.

## Layout

| Path | What |
|---|---|
| `src/spike/spike_stream.cpp` | the plugin: tile streaming, level-of-detail tree, preload, night effects, menu, About window |
| `src/spike/lamp_obj.*` | writes the lamp light objects (dusk groups, night effects) |
| `src/spike/far_look.*` | which lamps of far streets are drawn, how bright and in which colour |
| `src/lamps/placer.*` | turns road chains and lamp rules into lamps; regional lamp mix and night policy |
| `src/scenery/` | scenery pack order, library resolution, DSF and .net readers, own LZMA/7z decoder |
| `src/spike/windows.inc` | connects the windows to the settings |
| `src/ui/` | LumenGrid's windows: look, controls, pages, and drawing them in X-Plane |
| `assets/` | the LumenGrid icon and the Montserrat font |
| `third_party/` | Dear ImGui and Lucide icons, unchanged, with their licences |
| `src/common/` | geodesy, logging, PNG writer |
| `tests/` | host-only tests (no X-Plane needed) |
| `tools/` | development helpers (deploy, benchmark waiter, toolchain fetcher) |
| `docs/` | research notes and measurements from development |

LumenGrid's own code is original. Its windows also use Dear ImGui (MIT), Lucide icons (ISC) and the Montserrat font
(SIL Open Font License): see [third_party/README.md](third_party/README.md). It reads X-Plane's scenery and library files but never changes anything in the
X-Plane folder, the registry or other programs.

## License

GNU General Public License v3.0 or later: see [LICENSE](LICENSE). You may use, study, change and share
LumenGrid; if you distribute a changed version, its full source must be shared under the same license,
and the credits above must be kept.
