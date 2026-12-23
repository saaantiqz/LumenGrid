// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// LumenGrid's settings window: what it shows and what the user did with it. No X-Plane calls and no settings logic here:
// the plugin fills a Model, draws, and acts on the returned Actions.
#include "ui/kit.h"

#include <string>
#include <vector>

namespace ui {

enum class Page { kOverview, kLights, kColour, kPerformance, kRegions, kNight, kPresets };

struct Model {
    // Settings, in the same whole steps as the sliders of the old window.
    int bright = 80;     // 25-200 %
    int quality = 2;     // 0-3
    int boost = 25;      // 0-60, shown as 0.00-0.60
    int traffic = 70, houses = 70, extras = 100;  // 0-200 %
    bool update_check = true;

    struct Preset { std::string name; bool user = false; };
    std::vector<Preset> presets;
    int active = -1;        // in `presets`: the one loaded last; -1 none
    bool modified = false;  // something was changed since

    // Status
    bool on = true, ready = true, redo = false;
    int areas_done = 0, areas = 0;
    std::string lights;          // "1.2 million"
    float draw_km = 0, load_km = 0;
    int guard_fps = 0;           // > 0: the FPS guard has shortened the distance, at this frame rate
    int dimmed = 0;              // > 0: percent taken off at this altitude

    // "What's new" card; empty title: not shown
    std::string news_title, news_line, news_button;

    enum Applying { kIdle, kApplying, kApplied } applying = kIdle;
};

struct Actions {
    bool close = false, drag_start = false, dragging = false;
    bool settings = false;       // a value above was changed
    bool lamps = false;          // `on` was switched
    bool update_check = false;
    int load_preset = -1;
    bool news_dismiss = false, news_open = false;
};

struct View {  // what the window itself remembers while it is open
    Page page = Page::kOverview;
    float scroll[7] = {};
    float scroll_to[7] = {};
};

Actions draw_settings(Ui& u, View& v, Model& m);

constexpr int kWindowW = 940, kWindowH = 660, kWindowMinW = 760, kWindowMinH = 520;

}  // namespace ui
