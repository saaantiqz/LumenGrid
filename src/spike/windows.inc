// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Part of spike_stream.cpp (inside its namespace): connects LumenGrid's windows (src/ui) to the settings. The windows
// only show values and report what the user did; everything that acts is the same code the old window uses. If a new
// window cannot start, the reason goes to the log and the old one opens instead (show_*_plain).

ui::Window g_w_set, g_w_about, g_w_notice, g_w_invite, g_w_msg;
bool g_new_ui = true;             // false: the new windows do not work here, use the old ones until X-Plane restarts
int g_set_wait = 0;               // frames since it was opened without X-Plane drawing it
ui::Model g_m;
ui::View g_v;
int g_about_tab = 0;
std::string g_notice_head, g_notice_text;
bool g_notice_offer = false;
std::string g_msg_text;
double g_msg_t0 = 0;

void ui_log(const char* s) { log("stream: %s", s); }
std::string font_dir() { return g_dir + "fonts" + plat::kSep; }
std::string xp_font_dir() { return g_xp_root + "Resources" + plat::kSep + "fonts" + plat::kSep; }
bool vr_on() { return dr_vr && XPLMGetDatai(dr_vr) != 0; }

// ---- what the window remembers: LumenGrid_window.txt, apart from the settings, so older versions are not disturbed ----
struct WinState { int x = 0, y = 0, w = 0, h = 0; std::string seen, preset; } g_ws;  // w 0: never placed; seen: version whose news was dismissed
std::string winstate_path() { return g_dir + "LumenGrid_window.txt"; }
void save_winstate() {
    char b[160];
    std::snprintf(b, sizeof b, "window %d %d %d %d\n", g_ws.x, g_ws.y, g_ws.w, g_ws.h);
    write_file(winstate_path(), std::string("LumenGrid window (safe to delete)\n") + b + "seen_version " + g_ws.seen + "\npreset " + g_ws.preset + "\n");
}
void load_winstate() {
    std::string t, prefs;
    if (!read_file(winstate_path(), t)) {
        if (!read_file(prefs_path(), prefs)) g_ws.seen = kVersion;  // a new install, not an update: no news to show
        return;
    }
    auto value = [&](const char* key) {
        const std::string k = std::string("\n") + key + " ";
        const size_t p = t.find(k);
        if (p == std::string::npos) return std::string();
        const size_t a = p + k.size(), e = t.find_first_of("\r\n", a);
        return t.substr(a, e == std::string::npos ? e : e - a);
    };
    WinState s;
    if (std::sscanf(value("window").c_str(), "%d %d %d %d", &s.x, &s.y, &s.w, &s.h) != 4 || s.w < 100 || s.h < 100 || s.w > 10000 || s.h > 10000) s.w = 0;
    s.seen = value("seen_version");
    s.preset = value("preset");
    g_ws = s;
}
void remember_place() {
    if (!g_w_set.id() || g_w_set.in_vr() || g_w_set.popped_out()) return;
    int l, t, r, b;
    g_w_set.geometry(l, t, r, b);
    if (l == g_ws.x && t == g_ws.y && r - l == g_ws.w && t - b == g_ws.h) return;
    g_ws.x = l; g_ws.y = t; g_ws.w = r - l; g_ws.h = t - b;
    save_winstate();
}

// ---- the message in the corner of the settings window ----
double g_note_until = 0;
void ui_note(ui::Model::Note kind, const std::string& text, double seconds = 2.5) {
    g_m.note = kind;
    g_m.note_text = text;
    g_note_until = qpc_us() + seconds * 1e6;
}

void ui_note_text(bool ok, const char* text) { ui_note(ok ? ui::Model::kDone : ui::Model::kBad, text, 5); }

// ---- values <-> the window ----
int pct(float v) { return (int)std::lround(v * 100); }
bool same_look(const Settings& a, const Settings& b) {  // everything a preset holds
    auto eq = [](float x, float y) { return std::fabs(x - y) < 0.0051f; };
    return eq(a.bright, b.bright) && a.range_km == b.range_km && eq(a.opt.traffic, b.opt.traffic) && eq(a.opt.houses, b.opt.houses) && eq(a.opt.extras, b.opt.extras) &&
           a.opt.motorway == b.opt.motorway && a.opt.country == b.opt.country && a.fade == b.fade && eq(a.color, b.color) && eq(a.alt_dim, b.alt_dim) &&
           a.late_night == b.late_night && a.quality == b.quality && eq(a.merge_boost, b.merge_boost);
}
// Auto -1, dark 0, lit 1 in the settings; Auto, Lit, Dark on the buttons.
int road_button(int v) { return v < 0 ? 0 : v > 0 ? 1 : 2; }
int8_t road_value(int k) { return (int8_t)(k == 0 ? -1 : k == 1 ? 1 : 0); }
int range_slider(int km) { return km ? std::clamp(km, kRangeMinKm, kRangeMaxKm) : kRangeMaxKm; }
static_assert(ui::kKmMin == kRangeMinKm && ui::kKmMax == kRangeMaxKm);

void fill_status() {  // once a second
    int ready = 0, busy = 0, redo = 0;
    for (auto& [k, t] : g_tiles) {
        (t.state == T_READY || t.state == T_EMPTY ? ready : busy)++;
        if (t.repl) ++redo;
    }
    g_m.areas = ready + busy;
    g_m.redo = redo && !busy;
    g_m.areas_done = g_m.redo ? ready - redo : ready;
    const size_t held = held_lights();
    char b[32];
    if (held >= 1000000) std::snprintf(b, sizeof b, "%.1f million", held / 1e6);
    else if (held >= 1000) std::snprintf(b, sizeof b, "%zu,%03zu", held / 1000, held % 1000);
    else std::snprintf(b, sizeof b, "%zu", held);
    g_m.lights = b;
    g_m.draw_km = (float)(g_vis_radius / 1000);
    g_m.load_km = (float)(g_radius / 1000);
    g_m.guard_fps = g_guard.limit_km > 0 ? std::max(1, (int)std::lround(g_guard_fps)) : 0;
    g_m.dimmed = g_alt_factor < 0.999f ? (int)std::lround((1 - g_alt_factor) * 100) : 0;
}
void fill_airports() {
    g_m.airports.clear();
    for (const auto& o : spike::parse_off_near(g_set.off_near))
        g_m.airports.push_back({o.icao, o.km, !g_airports_ready ? -1 : g_airports.centers.count(o.icao) ? 1 : 0});
}
void fill_model() {
    const Settings s = ui_settings();
    g_m.bright = pct(s.bright);
    g_m.quality = s.quality;
    g_m.boost = pct(s.merge_boost);
    g_m.traffic = pct(s.opt.traffic);
    g_m.houses = pct(s.opt.houses);
    g_m.extras = pct(s.opt.extras);
    g_m.color = 100 + pct(s.color);
    g_m.alt_dim = pct(s.alt_dim);
    g_m.motorway = road_button(s.opt.motorway);
    g_m.country = road_button(s.opt.country);
    g_m.range_km = range_slider(s.range_km);
    g_m.fps = s.fps_target ? s.fps_target : ui::kFpsMin;
    g_m.fade = s.fade;
    g_m.late_night = s.late_night;
    g_m.update_check = g_update_check;
    g_m.on = g_on;
    g_m.ready = g_scenery_ready;

    static int gen = -1;
    if (gen != g_presets_gen) {
        gen = g_presets_gen;
        g_m.presets.clear();
        for (const auto& p : g_presets) g_m.presets.push_back({p.name, p.user});
    }
    g_m.active = -1;
    for (size_t i = 0; i < g_presets.size() && g_m.active < 0; ++i)
        if (g_presets[i].name == g_ws.preset) g_m.active = (int)i;
    if (g_m.active < 0)
        for (size_t i = 0; i < g_presets.size() && g_m.active < 0; ++i)
            if (same_look(g_presets[i].s, s)) { g_m.active = (int)i; g_ws.preset = g_presets[i].name; }
    g_m.modified = g_m.active >= 0 && !same_look(g_presets[g_m.active].s, s);

    static std::string off = "?";
    static bool known = false;
    if (off != g_set.off_near || known != g_airports_ready) { off = g_set.off_near; known = g_airports_ready; fill_airports(); }
    static double last = 0;
    if (qpc_us() - last > 1e6) { last = qpc_us(); fill_status(); }

    g_m.news_title.clear();
    if (!g_newer.empty() && g_newer != g_skip_ver) {
        g_m.news_title = "Version " + g_newer + " is out";
        g_m.news_line = std::string("You have ") + kVersion + ".";
        g_m.news_button = "Download page";
    } else if (g_ws.seen != kVersion) {
        g_m.news_title = std::string("Version ") + kVersion;
        g_m.news_line = "Lights stay put, less CPU.";
        g_m.news_button = "What\xE2\x80\x99s new?";
    }
    g_m.update_item = g_newer.empty() ? "Check for updates" : "Get version " + g_newer;
    g_m.can_pop_out = !vr_on();
    g_m.popped_out = g_w_set.popped_out();

    if (ui_pending()) ui_note(ui::Model::kBusy, "Applying...");
    else if (g_m.note == ui::Model::kBusy) ui_note(ui::Model::kDone, "Applied", 2);
    else if (qpc_us() > g_note_until) g_m.note = ui::Model::kNone;
}
void applied() { ui_note(ui::Model::kDone, "Applied", 2); }

// ---- presets ----
void set_active_preset(const std::string& name) { g_ws.preset = name; save_winstate(); }
void load_preset(int i) {
    if (i < 0 || i >= (int)g_presets.size()) return;
    g_preset_i = i;
    apply_settings(spike::keep_machine(g_presets[i].s, g_set));
    sync_settings_ui();
    set_active_preset(g_presets[i].name);
    ui_note(ui::Model::kDone, "Loaded: " + g_presets[i].name);
}
// A name that works as a file name on every system. Letters with accents stay.
std::string preset_file_name(const std::string& typed) {
    std::string n;
    for (char c : typed)
        if ((unsigned char)c >= 32 && c != 127 && !std::strchr("\\/:*?\"<>|", c)) n += c;
    while (!n.empty() && (n.back() == ' ' || n.back() == '.')) n.pop_back();
    while (!n.empty() && (n[0] == ' ' || n[0] == '.')) n.erase(0, 1);
    std::string up;
    for (char c : n.substr(0, n.find('.'))) up += (char)std::toupper((unsigned char)c);
    static const char* const kDevices[] = {"CON", "PRN", "AUX", "NUL"};  // Windows does not allow these
    for (const char* d : kDevices) if (up == d) return "";
    if (up.size() == 4 && (up.compare(0, 3, "COM") == 0 || up.compare(0, 3, "LPT") == 0) && std::isdigit((unsigned char)up[3])) return "";
    return n;
}
void save_preset(const std::string& typed) {
    const std::string name = preset_file_name(typed);
    if (name.empty()) { ui_note(ui::Model::kBad, "That name cannot be used for a file.", 4); return; }
    for (const auto& p : g_presets)
        if (!p.user && p.name == name) { ui_note(ui::Model::kBad, "A built-in preset has that name.", 4); return; }
    plat::make_dir(presets_dir());
    if (!write_file(presets_dir() + name + ".txt", settings_to_text(ui_settings(), name))) { ui_note(ui::Model::kBad, "Could not save the preset (see Log.txt).", 5); return; }
    scan_presets();
    for (size_t i = 0; i < g_presets.size(); ++i)
        if (g_presets[i].user && g_presets[i].name == name) g_preset_i = (int)i;
    set_active_preset(name);
    g_v.save_name.clear();
    ui_note(ui::Model::kDone, "Saved: " + name);
}

// ---- airports ----
void set_airports(const std::vector<spike::OffNear>& list) {
    Settings s = ui_settings();
    s.off_near = spike::off_near_text(list);
    apply_settings(s);
    g_ui.off_near = s.off_near;
    applied();
}
void add_airports(const std::string& typed, float km) {
    std::string text, tok;
    char suffix[24];
    std::snprintf(suffix, sizeof suffix, ":%g", km);
    for (char c : typed + " ") {
        if (c != ' ' && c != ',' && c != ';' && c != '\t') { tok += c; continue; }
        if (!tok.empty()) text += tok + (tok.find(':') == std::string::npos ? suffix : "") + " ";
        tok.clear();
    }
    const auto add = spike::parse_off_near(text);
    if (add.empty()) { g_m.airport_error = "That is no airport code. Codes have 3 to 7 letters or digits, like EGLL."; return; }
    auto list = spike::parse_off_near(g_set.off_near);
    std::string missing;
    int added = 0, n_missing = 0;
    for (const auto& o : add) {
        if (g_airports_ready && !g_airports.centers.count(o.icao)) { missing += (missing.empty() ? "" : ", ") + o.icao; ++n_missing; continue; }
        auto it = std::find_if(list.begin(), list.end(), [&](const spike::OffNear& x) { return x.icao == o.icao; });
        if (it != list.end()) it->km = o.km;
        else if (list.size() < 64) list.push_back(o);
        ++added;
    }
    g_m.airport_error = !n_missing ? "" : missing + (n_missing > 1 ? " were" : " was") + " not found in your scenery. Check the code.";
    if (missing.empty()) g_v.airport.clear(); else g_v.airport = missing;
    if (added) { g_v.airport_km = "5"; set_airports(list); }
}

// ---- the settings window ----
void show_about();
void menu_cb(void*, void* item);
void close_settings() {
    remember_place();
    log("stream: settings: window closed; it took %.0f us per frame to make and %.0f us to draw", g_w_set.build_us(), g_w_set.draw_us());
    g_w_set.show(false);
    g_set_open = false;
}
void act(const ui::Actions& a) {
    const ui::Model& m = g_m;
    if (a.settings) {  // only what was moved: a value from a hand-edited file keeps its other digits
        if (m.bright != pct(g_ui.bright)) g_ui.bright = m.bright / 100.0f;
        if (m.boost != pct(g_ui.merge_boost)) g_ui.merge_boost = m.boost / 100.0f;
        if (m.traffic != pct(g_ui.opt.traffic)) g_ui.opt.traffic = m.traffic / 100.0f;
        if (m.houses != pct(g_ui.opt.houses)) g_ui.opt.houses = m.houses / 100.0f;
        if (m.extras != pct(g_ui.opt.extras)) g_ui.opt.extras = m.extras / 100.0f;
        if (m.color != 100 + pct(g_ui.color)) g_ui.color = (m.color - 100) / 100.0f;
        if (m.alt_dim != pct(g_ui.alt_dim)) g_ui.alt_dim = m.alt_dim / 100.0f;
        g_ui.quality = std::clamp(m.quality, 0, 3);
        g_ui.opt.motorway = road_value(m.motorway);
        g_ui.opt.country = road_value(m.country);
        g_ui_changed_at = qpc_us();
    }
    if (a.range) { set_range_now(m.range_km >= kRangeMaxKm ? 0 : m.range_km); applied(); }
    if (a.fps) { set_fps_now(m.fps < 15 ? 0 : m.fps); applied(); }
    if (a.fade) { g_ui.fade = m.fade; Settings s = g_set; s.fade = m.fade; apply_settings(s); applied(); }
    if (a.late_night) { g_ui.late_night = m.late_night; Settings s = g_set; s.late_night = m.late_night; apply_settings(s); applied(); }
    if (a.update_check) { g_update_check = m.update_check; save_prefs(); applied(); }
    if (a.lamps) menu_cb(nullptr, (void*)(intptr_t)(m.on ? M_ON : M_OFF));
    if (a.load_preset >= 0) load_preset(a.load_preset);
    if (!a.save_as.empty()) save_preset(a.save_as);
    if (a.copy) {
        if (clipboard_set(settings_to_text(ui_settings(), "shared"))) ui_note(ui::Model::kDone, "Copied. Paste it in a message to share.", 4);
        else ui_note(ui::Model::kBad, "Could not use the clipboard.", 4);
    }
    if (a.paste) {
        std::string t;
        Settings s = g_set;
        if (clipboard_get(t) && settings_from_text(t, s)) {
            apply_settings(spike::keep_machine(s, g_set));
            sync_settings_ui();
            set_active_preset("");
            ui_note(ui::Model::kDone, "Settings pasted and applied.", 4);
        } else ui_note(ui::Model::kBad, "The clipboard holds no LumenGrid settings.", 4);
    }
    if (a.open_folder) { plat::make_dir(presets_dir()); plat::open_external(presets_dir()); }
    if (a.rescan) {
        scan_presets();
        const int mine = (int)std::count_if(g_presets.begin(), g_presets.end(), [](const Preset& p) { return p.user; });
        ui_note(ui::Model::kDone, mine == 1 ? "1 preset of yours found." : std::to_string(mine) + " presets of yours found.");
    }
    if (!a.add_airports.empty()) add_airports(a.add_airports, a.add_km);
    if (a.remove_airport >= 0) {
        auto list = spike::parse_off_near(g_set.off_near);
        g_m.airport_error.clear();
        if (a.remove_airport < (int)list.size()) { list.erase(list.begin() + a.remove_airport); set_airports(list); }
    }
    if (a.news_open || a.news_dismiss) {
        if (!g_newer.empty() && g_newer != g_skip_ver) {
            if (a.news_open) plat::open_external(kDownloadUrl);
            else { g_skip_ver = g_newer; save_prefs(); }
        } else {
            g_ws.seen = kVersion;
            save_winstate();
            if (a.news_open) { g_about_tab = 1; show_about(); }
        }
    }
    if (a.about) { g_about_tab = 0; show_about(); }
    if (a.report) make_bug_report();
    if (a.reload) { reload_prefs_file(); ui_note(ui::Model::kDone, "Settings file read again."); }
    if (a.update_now) menu_cb(nullptr, (void*)M_UPDATE);
    if (a.pop_out) {
        if (!g_w_set.popped_out()) { remember_place(); g_w_set.pop_out(true); log("stream: settings: window moved out of X-Plane"); }
        else { g_w_set.pop_out(false); place_settings(); }
    }
    if (a.close) close_settings();
}
void settings_build(ui::Window& w, void*) {
    fill_model();
    ui::Ui u{&w.fonts(), w.scale(), w.size(), nullptr};
    const ui::Actions a = ui::draw_settings(u, g_v, g_m);
    static bool dragging = false;
    if (a.dragging) w.drag(a.drag_start);
    else if (dragging) remember_place();
    dragging = a.dragging;
    act(a);
}
// Where it was, if that is still on a screen; else in the middle of the screen with the mouse. Always fully visible.
void place_settings() {
    if (vr_on()) { g_w_set.to_vr(ui::kWindowW, ui::kWindowH); return; }
    const Box s = target_screen("settings");
    std::vector<Box> all = g_mons;
    if (all.empty()) all.push_back(s);
    int W = g_ws.w ? g_ws.w : ui::kWindowW, H = g_ws.w ? g_ws.h : ui::kWindowH, x = 0, y = 0;
    W = std::max(W, ui::kWindowMinW);
    H = std::max(H, ui::kWindowMinH);
    bool fits = false;
    if (g_ws.w)
        for (const Box& m : all) fits |= g_ws.x >= m.l && g_ws.x + W <= m.r && g_ws.y <= m.t && g_ws.y - H >= m.b;
    if (fits) { x = g_ws.x; y = g_ws.y; }
    else {
        W = std::min(W, s.r - s.l);
        H = std::min(H, s.t - s.b);
        fit_window(s, W, H, x, y);
    }
    g_w_set.place(x, y, W, H);
    g_w_set.limits(std::min(W, ui::kWindowMinW), std::min(H, ui::kWindowMinH));
}
void new_ui_broken(const char* why) {
    log("stream: the new windows do not work here (%s): using the old ones until X-Plane is restarted", why);
    g_new_ui = false;
    g_set_open = false;
    for (ui::Window* w : {&g_w_set, &g_w_about, &g_w_notice, &g_w_invite, &g_w_msg}) w->show(false);
}
void show_settings() {
    if (g_new_ui && !g_w_set.id()) {
        ui::g_clipboard_get = plat::clipboard_get;
        ui::g_clipboard_set = plat::clipboard_set;
        const Box s = target_screen("settings");
        int x, y;
        fit_window(s, ui::kWindowW, ui::kWindowH, x, y);
        if (!g_w_set.create(x, y, ui::kWindowW, ui::kWindowH, font_dir(), xp_font_dir(), ui::Method::kAuto, settings_build, nullptr, ui_log, true)) new_ui_broken("X-Plane did not make the window");
    }
    if (!g_new_ui) { show_settings_plain(); return; }
    scan_presets();
    sync_settings_ui();
    if (!g_set_open || !g_w_set.popped_out()) place_settings();
    g_w_set.show(true);
    g_set_open = true;
    g_set_wait = 0;
}
// Every frame. A closed window costs one test.
void windows_tick() {
    if (!g_set_open) return;
    if (!g_w_set.visible()) { g_set_open = false; return; }  // closed by X-Plane (a window of its own, for example)
    const char* why = nullptr;
    if (g_w_set.failed()) why = "its content could not be made, see above";
    else if (g_w_set.draws() > 0) g_set_wait = 0;
    else if (++g_set_wait > 200) why = "X-Plane never drew the window";
    if (!why) return;
    new_ui_broken(why);
    show_settings_plain();
}

// ---- the small windows ----
// Opens `w` (made on first use) at the top or in the middle of the screen. False: not possible, use the old one.
bool open_small(ui::Window& w, int W, int H, bool at_top, ui::Window::Build build, const char* what) {
    if (!g_new_ui || w.failed()) return false;
    if (!w.id() && !w.create(0, H, W, H, font_dir(), xp_font_dir(), ui::Method::kAuto, build, nullptr, ui_log)) return false;
    if (vr_on()) w.to_vr(W, H);
    else {
        const Box s = target_screen(what);
        W = std::min(W, s.r - s.l);
        H = std::min(H, s.t - s.b);
        int x, y;
        fit_window(s, W, H, x, y);
        if (at_top) y = std::max(s.t - 60, s.b + H);
        w.place(x, y, W, H);
    }
    w.show(true);
    return true;
}
void small_drag(ui::Window& w, const ui::SmallActions& a) {
    if (a.dragging) w.drag(a.drag_start);
    if (a.close) w.show(false);
}
void about_build(ui::Window& w, void*) {
    ui::Ui u{&w.fonts(), w.scale(), w.size(), nullptr};
    bool page = false;
    small_drag(w, ui::draw_about(u, g_about_tab, kVersion, page));
    if (page) plat::open_external(kDownloadUrl);
}
void show_about() {
    if (!open_small(g_w_about, ui::kAboutViewW, ui::kAboutViewH, false, about_build, "about")) show_about_plain();
}
void notice_build(ui::Window& w, void*) {
    ui::Ui u{&w.fonts(), w.scale(), w.size(), nullptr};
    const ui::NoticeAction a = ui::draw_notice(u, g_notice_head.c_str(), g_notice_text.c_str(), g_notice_offer);
    if (a.download) plat::open_external(kDownloadUrl);
    if (a.skip) { g_skip_ver = g_newer; save_prefs(); }
    small_drag(w, a);
}
void show_update_notice(const std::string& head, const std::string& text, bool offer) {
    g_notice_head = head;
    g_notice_text = text;
    g_notice_offer = offer;
    if (!open_small(g_w_notice, ui::kNoticeW, ui::kNoticeH, true, notice_build, "update notice")) show_update_notice_plain(head + ". " + text, offer);
}

// ---- the invitation to Discord: once, and never again ----
// Noted in two places, so that neither a new LumenGrid folder nor a reset of X-Plane's preferences brings it back. And noted
// before it is shown: should X-Plane end right then it is lost, but it cannot come twice. Where it cannot be noted it does not show.
constexpr double kInviteAfterS = 8;  // seconds of X-Plane running freely, after the scenery is known
enum { kInviteWaits, kInviteOpened, kInviteDone };
int g_invite = kInviteWaits;
std::string once_path(bool plugin) { return (plugin ? g_dir : g_xp_root + "Output" + plat::kSep + "preferences" + plat::kSep) + "LumenGrid_once.txt"; }
bool invite_noted(bool plugin) { std::string t; return read_file(once_path(plugin), t); }  // whatever is in it: better never than twice
bool note_invite() {
    for (const bool plugin : {false, true})
        if (!invite_noted(plugin)) write_file(once_path(plugin), "LumenGrid messages that come only once, and were shown:\ndiscord\n");
    return invite_noted(false) || invite_noted(true);
}
void invite_build(ui::Window& w, void*) {
    ui::Ui u{&w.fonts(), w.scale(), w.size(), nullptr};
    static const std::string text = std::string("Thanks for flying with LumenGrid ") + (version_less(kVersion, "2.1") ? "2.1" : kVersion) +
                                    "! Get help, share your screenshots and be the first to hear about updates.";
    const ui::InviteAction a = ui::draw_invite(u, text.c_str(), kDiscordUrl + 8);  // (without https://)
    if (a.join) plat::open_external(kDiscordUrl);
    small_drag(w, a);
}
bool open_invite() { return open_small(g_w_invite, ui::kInviteW, ui::kInviteH, false, invite_build, "invitation"); }
void invite_plain() {
    g_w_invite.show(false);
    show_update_notice_plain(std::string("Join the Discord: ") + (kDiscordUrl + 8) + ". Shown only once, never again.", false);
}
// Every frame; one test once it is done.
void invite_tick() {
    if (g_invite == kInviteDone) return;
    static double last = 0, ran = 0;
    static int undrawn = 0;
    if (g_invite == kInviteOpened) {
        const bool broken = g_w_invite.failed() || ++undrawn > 200;
        if (!broken && g_w_invite.draws() == 0 && g_w_invite.visible()) return;
        g_invite = kInviteDone;
        if (broken) invite_plain();
        return;
    }
    const double now = qpc_us();
    ran = g_scenery_ready ? ran + std::min((now - last) / 1e6, 0.1) : 0;  // (while X-Plane loads its frames take long: they hardly count)
    last = now;
    if (ran < kInviteAfterS || g_set_open || g_w_about.visible() || g_w_notice.visible()) return;
    g_invite = kInviteDone;
    if (invite_noted(false) || invite_noted(true)) { note_invite(); return; }  // (in both places again)
    if (!note_invite()) { log("stream: the invitation to Discord is not shown: that it was could not be saved"); return; }
    log("stream: invitation to Discord shown, this one time");
    if (open_invite()) g_invite = kInviteOpened;
    else invite_plain();
}

constexpr double kMsgS = 3.0;
void msg_build(ui::Window& w, void*) {
    const double age = (qpc_us() - g_msg_t0) / 1e6;
    ui::Ui u{&w.fonts(), w.scale(), w.size(), nullptr};
    const float t = (float)std::clamp(std::min(age / 0.12, (kMsgS - age) / 0.2), 0.0, 1.0);
    if (ui::draw_message(u, g_msg_text.c_str(), t) || age > kMsgS) w.show(false);
}
void toast(const std::string& text) {
    g_msg_text = text;
    g_msg_t0 = qpc_us();
    if (g_new_ui && !g_w_msg.id() && !g_w_msg.create(0, ui::kMessageH, 300, ui::kMessageH, font_dir(), xp_font_dir(), ui::Method::kAuto, msg_build, nullptr, ui_log)) { toast_plain(text); return; }
    const int W = (int)std::ceil(g_w_msg.id() ? g_w_msg.text_width(ui::kMedium, 13, text.c_str()) : 0) + ui::kMessagePad + 4;
    if (open_small(g_w_msg, W, ui::kMessageH, true, msg_build, "message")) log("stream: %s", text.c_str());
    else toast_plain(text);
}

void vr_changed() {  // entering or leaving VR with windows open: they come along
    if (g_set_open && !g_w_set.popped_out()) place_settings();
    if (g_w_about.visible()) show_about();
    if (g_w_notice.visible()) show_update_notice(g_notice_head, g_notice_text, g_notice_offer);
    if (g_w_invite.visible()) open_invite();
}
void destroy_windows() {
    if (g_set_open) remember_place();
    g_set_open = false;
    for (ui::Window* w : {&g_w_set, &g_w_about, &g_w_notice, &g_w_invite, &g_w_msg}) w->destroy();
}
