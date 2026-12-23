# Code, fonts and icons that are not our own

Everything here is unchanged from its official source and compatible with LumenGrid's licence (GPL v3 or later).

| What | Version | Official source | Licence | Used for |
|---|---|---|---|---|
| Dear ImGui (`imgui/`) | 1.93.1 | https://github.com/ocornut/imgui | MIT (`imgui/LICENSE.txt`) | building the shapes and text of LumenGrid's windows |
| Montserrat (`../assets/fonts/`) | commit 555facf, 2026-03-27 | https://github.com/JulietaUla/Montserrat | SIL Open Font License 1.1 (`../assets/fonts/OFL.txt`) | all text in LumenGrid's windows |

`src/ui/panel_api.h` repeats a few type and function declarations from the X-Plane SDK 4.4
(https://github.com/X-Plane/xpsdk, its licence allows this), so the plugin can use X-Plane 12.4.4's own drawing and still
load in older versions.
