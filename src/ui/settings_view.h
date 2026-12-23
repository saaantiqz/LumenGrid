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

constexpr int kKmMin = 20, kKmMax = 300;    // distance slider; the right end is the horizon
constexpr int kFpsMin = 10, kFpsMax = 120;  // FPS guard slider; below 15 is off

struct Model {
    // Settings, in the same whole steps as the sliders of the old window.
    int bright = 80;     // 25-200 %
    int quality = 2;     // 0-3
    int boost = 25;      // 0-60, shown as 0.00-0.60
    int traffic = 70, houses = 70, extras = 100;  // 0-200 %
    int color = 100;     // 0 all orange, 100 the real mix, 200 all white
    int range_km = kKmMax;
    int fps = kFpsMin;
    int alt_dim = 0;     // 0-70 %
    int motorway = 0, country = 0;  // 0 Auto, 1 Lit, 2 Dark
    bool fade = false, late_night = true;
    bool update_check = true;

    struct Airport { std::string code; float km = 5; int found = 1; };  // found: 1 yes, 0 not in any apt.dat, -1 not known yet
    std::vector<Airport> airports;  // no LumenGrid lights near these
    std::string airport_error;      // about the code typed last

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
    std::string update_item = "Check for updates";
    bool can_pop_out = false, popped_out = false;

    enum Note { kNone, kBusy, kDone, kBad } note = kNone;  // message in the corner
    std::string note_text;
};

struct Actions {
    bool close = false, drag_start = false, dragging = false;
    bool settings = false;       // brightness, quality, boost, traffic, houses, extras, color, alt_dim, motorway or country
    bool range = false, fps = false, fade = false, late_night = false, update_check = false;
    bool lamps = false;          // `on` was switched
    int load_preset = -1;
    std::string save_as;         // save the settings as a preset with this name
    bool copy = false, paste = false, open_folder = false, rescan = false;
    std::string add_airports;    // as typed: "EGLL" or "EGLL KJFK:8"
    float add_km = 5;
    int remove_airport = -1;
    bool news_dismiss = false, news_open = false;
    bool about = false, report = false, reload = false, update_now = false, pop_out = false;
};

struct View {  // what the window itself remembers while it is open
    Page page = Page::kOverview;
    float scroll[7] = {};
    float scroll_to[7] = {};
    std::string save_name, airport, airport_km = "5";
};

Actions draw_settings(Ui& u, View& v, Model& m);

constexpr int kWindowW = 940, kWindowH = 660, kWindowMinW = 880, kWindowMinH = 520;

}  // namespace ui
