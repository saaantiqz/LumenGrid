// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// The whole plugin in the stand-in for X-Plane: opens the settings window, uses every control with the mouse and the
// keyboard like a person, and compares with LumenGrid_prefs.txt. test_settings <work folder> <fonts folder> <mode> [UI size]
#include <XPLMDefs.h>
#include <XPLMPlugin.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "common/png_write.h"
#include "fake_xp/fake_xplm.h"
#include "ui/kit.h"

namespace fs = std::filesystem;
extern "C" {
int XPluginStart(char*, char*, char*);
void XPluginStop();
int XPluginEnable();
void XPluginDisable();
void XPluginReceiveMessage(int, int, void*);
}
// The system outside X-Plane, as the test wants it.
std::string t_clip, t_opened, t_web;
bool t_clip_ok = true;
namespace plat {
bool clipboard_set(const std::string& s) { if (t_clip_ok) t_clip = s; return t_clip_ok; }
bool clipboard_get(std::string& s) { s = t_clip; return t_clip_ok; }
void open_external(const std::string& s) { t_opened = s; }
std::string https_get(const char*, const char*, const char*) { return t_web; }
}  // namespace plat

namespace {
int fails = 0, checks = 0;
void check(bool ok, const std::string& what) { ++checks; if (!ok) { ++fails; std::printf("FAIL: %s\n", what.c_str()); } }
struct Spot { ui::Rect r; fake::Geo g; int frame; };
std::map<std::string, Spot> spots;
int now = 0;
void probe(const char* id, ui::Rect r) { fake::Geo g; if (fake::drawing_window(g)) spots[id] = {r, g, now}; }
void frames(int n) { for (int i = 0; i < n; ++i) { ++now; fake::frame(); } }
void wait(double s) { const auto t = std::chrono::steady_clock::now(); while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() < s) { frames(1); std::this_thread::sleep_for(std::chrono::milliseconds(8)); } }
bool there(const std::string& id) { frames(1); auto it = spots.find(id); return it != spots.end() && it->second.frame == now; }
bool point(const std::string& id, float fx = 0.5f, float fy = 0.5f) {  // the mouse onto a control
    if (!there(id)) { check(false, "control is there: " + id); return false; }
    const Spot& s = spots[id];
    fake::mouse(s.g.l + (int)((s.r.x0 + s.r.w() * fx) / fake::cfg.scale), s.g.t - (int)((s.r.y0 + s.r.h() * fy) / fake::cfg.scale));
    frames(2);
    return true;
}
void press() { fake::button(true); frames(2); fake::button(false); frames(2); }
void click(const std::string& id) { if (point(id)) { press(); frames(3); } }
void drag(const std::string& id, double v, double lo, double hi, float knob = 8) {  // a slider to a value
    if (!there(id)) { check(false, "slider is there: " + id); return; }
    const Spot s = spots[id];
    const float k = fake::cfg.scale, a = s.r.x0 + (8 + knob) * k, b = s.r.x1 - (8 + knob) * k;
    const int y = s.g.t - (int)(s.r.cy() / k);
    fake::mouse(s.g.l + (int)((s.r.x0 + s.r.x1) / 2 / k), y); frames(2);
    fake::button(true); frames(2);
    fake::mouse(s.g.l + (int)std::lround((a + (b - a) * (v - lo) / (hi - lo)) / k), y); frames(2);
    fake::button(false); frames(2);
}
void type(const std::string& s) { for (char c : s) { if (!fake::keyboard_taken()) std::printf("  (no keyboard for %c of %s)\n", c, s.c_str()); fake::key(c, 0); frames(2); } }
void enter() { fake::key('\r', XPLM_VK_RETURN); frames(3); }
void type_value(const std::string& id, const std::string& v) { click(id + "/value"); frames(2); type(v); enter(); }

std::string dir;
std::string slurp(const std::string& f) { std::ifstream i(fs::u8path(f), std::ios::binary); std::stringstream s; s << i.rdbuf(); return s.str(); }
void spit(const std::string& f, const std::string& t) { std::ofstream(fs::u8path(f), std::ios::binary) << t; }
std::string pref(const std::string& key) {
    std::istringstream in(slurp(dir + "LumenGrid_prefs.txt"));
    for (std::string l; std::getline(in, l);)
        if (l.rfind(key + " ", 0) == 0) return l.substr(key.size() + 1);
    return "?";
}
void is(const std::string& key, const std::string& v) { check(pref(key) == v, key + " is " + v + " (file: " + pref(key) + ")"); }
void applied() { wait(1.45); }  // the plugin waits 1.2 s after the last change
void page(int i) { click("nav" + std::to_string(i)); wait(0.05); }
void picture(const std::string& name) {
    if (fake::cfg.scale != 1 && fake::cfg.scale != 1.5f) return;
    wait(0.3);
    fake::cfg.paint = true; frames(1); fake::cfg.paint = false;
    int w, h;
    auto p = fake::shot(w, h);
    lg::write_png_rgba(dir + "../../../" + name + ".png", w, h, p.data());
}

void values() {  // Lights and Colour
    page(1);  // Lights
    drag("bright", 120, 25, 200);
    drag("boost", 40, 0, 60);
    drag("traffic", 150, 0, 200);
    drag("houses", 20, 0, 200);
    drag("extras", 60, 0, 200);
    check(pref("traffic") == "0.70", "sliders wait before the lamps are reloaded");
    applied();
    const double b = std::atof(pref("brightness").c_str()), t = std::atof(pref("traffic").c_str());
    check(std::fabs(b - 1.20) < 0.015, "brightness slider (" + pref("brightness") + ")");
    check(std::fabs(t - 1.50) < 0.015, "traffic slider (" + pref("traffic") + ")");
    check(std::fabs(std::atof(pref("houses").c_str()) - 0.20) < 0.015, "houses slider");
    check(std::fabs(std::atof(pref("extras").c_str()) - 0.60) < 0.015, "car parks slider");
    check(std::fabs(std::atof(pref("merge_boost").c_str()) - 0.40) < 0.015, "far lights slider");
    // Exact values by typing; X-Plane must not see those keys, and gets the keyboard back.
    fake::sim_keys = 0;
    type_value("bright", "93");
    type_value("boost", "0.25");
    type_value("traffic", "0");
    type_value("houses", "999");  // too much: the most there is
    click("extras/value"); type("7"); check(fake::keyboard_taken(), "a text box takes the keyboard");
    fake::key(27, XPLM_VK_ESCAPE); frames(3);
    check(!fake::keyboard_taken(), "X-Plane gets the keyboard back");
    check(fake::sim_keys == 0, "no typed key reaches the sim");
    fake::key('a', XPLM_VK_A); check(fake::sim_keys == 1, "after typing, keys go to the sim");
    click("extras/value"); type("45"); point("drag", 0.7f, 0.9f); press();  // a click elsewhere also takes it
    applied();
    is("brightness", "0.93"); is("merge_boost", "0.25"); is("traffic", "0.00"); is("houses", "2.00"); is("extras", "0.45");
    // Double-click: default. Wheel: moves the slider under the mouse, not while the page scrolls.
    point("traffic", 0.3f); fake::button(true); frames(1); fake::button(false); frames(1); fake::button(true); frames(1); fake::button(false); frames(3);
    point("houses"); fake::wheel(-1); frames(2); fake::wheel(-1); frames(2);
    applied();
    is("traffic", "0.70"); is("houses", "1.92");

    page(2);  // Colour
    drag("color", 30, 0, 200, 10); applied();
    check(std::fabs(std::atof(pref("lamp_color").c_str()) + 0.70) < 0.015, "colour slider (" + pref("lamp_color") + ")");
    drag("color", 101, 0, 200, 10); applied(); is("lamp_color", "0.00");
    type_value("color", "150"); applied(); is("lamp_color", "0.50");

}
void roads() {  // Performance, Regions, Night
    page(3);  // Performance
    for (int q : {0, 1, 3, 2}) { click("quality/" + std::to_string(q)); applied(); is("quality", std::to_string(q)); }
    drag("range", 100, 20, 300);
    check(std::abs(std::atoi(pref("range_km").c_str()) - 100) <= 2, "distance acts at once (" + pref("range_km") + ")");
    type_value("range", "150"); is("range_km", "150");
    drag("range", 300, 20, 300); is("range_km", "0");
    type_value("fps", "30"); is("fps_target", "30");
    drag("fps", 10, 10, 120); is("fps_target", "0");
    type_value("altdim", "35"); applied(); is("high_alt_dim", "0.35");

    page(4);  // Regions
    const char* want[3] = {"-1", "1", "0"};  // Auto, Lit, Dark
    for (int k : {1, 2, 0}) {
        click("motorway/" + std::to_string(k)); click("country/" + std::to_string(2 - k)); applied();
        is("motorway", want[k]); is("country", want[2 - k]);
    }
    click("airport"); type("test"); click("airport_add"); frames(3); picture("regions-added");
    is("off_near", "TEST");
    click("airport"); type("tst2"); point("airport_km"); press(); fake::key(0, XPLM_VK_END); frames(2); fake::key(8, XPLM_VK_BACK); frames(2); type("8.5"); enter();
    is("off_near", "TEST TST2:8.5");
    click("airport"); type("ZZZZ"); enter();
    is("off_near", "TEST TST2:8.5");
    picture("regions-not-found");
    check(!there("tag2"), "an unknown airport is not added");
    fake::key(0, XPLM_VK_A, xplm_ControlFlag); frames(2); fake::key(8, XPLM_VK_BACK); frames(2); click("tag0"); frames(3);
    is("off_near", "TST2:8.5");
    click("tag0"); is("off_near", "-");

    page(5);  // Night
    click("fade"); is("fade_low", "1"); click("fade"); is("fade_low", "0");
    click("late"); is("late_night", "0"); click("late"); is("late_night", "1");

}
void presets() {
    page(0);  // Overview
    click("update"); is("update_check", "0"); click("update"); is("update_check", "1");
    click("quality/1"); drag("bright", 60, 25, 200); applied(); is("quality", "1");
    click("preset_open"); click("preset_menu/item4"); frames(3);  // Low-end PC
    is("range_km", "50"); is("quality", "0"); is("traffic", "0.00"); is("high_alt_dim", "0.00");
    click("lamps"); frames(2); check(fake::log_text.find("lamps") != std::string::npos, "log");
    click("lamps");

    page(6);  // Presets
    click("save_name"); type("M\xFCnchen/ test"); click("save"); frames(3);  // \xFC: u with dots, as X-Plane sends it
    const std::string mine = dir + "presets/M\xC3\xBCnchen test.txt";
    check(fs::exists(fs::u8path(mine)), "preset with an accent is saved");
    check(slurp(mine).find("LumenGrid preset: M\xC3\xBCnchen test\n") == 0 && slurp(mine).find("fps_target") == std::string::npos, "preset file is as before");
    t_clip.clear(); click("share0"); check(t_clip.find("LumenGrid preset: shared\n") == 0, "copy");
    t_clip = "LumenGrid preset: shared\nbrightness 1.50\nmotorway 1\nfps_target 60\n"; click("share1"); frames(2);
    is("brightness", "1.50"); is("motorway", "1"); is("fps_target", "0");
    t_clip = "hello"; click("share1"); is("brightness", "1.50");
    t_opened.clear(); click("share2"); check(t_opened.find("presets") != std::string::npos, "open folder");
    spit(dir + "presets/From a friend.txt", "LumenGrid preset: x\nbrightness 0.40\nunknown_line 7\nhouses 9\n");
    click("share3"); frames(20);
    check(there("load9") && there("load10"), "rescan finds a shared preset");
    click("load9"); is("brightness", "0.40"); is("houses", "2.00"); is("motorway", "-1");
    click("mine1"); is("range_km", "50");  // from the sidebar
    picture("presets-page");
}

void windows_and_menus() {
    // The ... menu
    auto more = [&](int i) { click("more"); click("more_menu/item" + std::to_string(i)); frames(4); };
    const int w0 = fake::windows_visible();
    more(0); check(fake::windows_visible() == w0 + 1, "About opens");
    check(there("tabs/1"), "About has its two tabs"); picture("about");
    click("tabs/1"); frames(12); picture("whats-new");
    t_opened.clear(); click("page"); check(t_opened.find("forums.x-plane.org") != std::string::npos, "download page");
    click("ok"); check(fake::windows_visible() == w0, "About closes");
    t_opened.clear(); more(1);
    check(fs::exists(dir + "LumenGrid_bug_report.txt") && !t_opened.empty(), "bug report is written");
    check(fake::windows_visible() == w0, "said in the window, not twice"); picture("bug-report");
    click("close"); fake::command("lumengrid/bug_report"); frames(2);
    check(fake::windows_visible() == 1, "a message shows on the screen"); picture("message");
    wait(3.2); check(fake::windows_visible() == 0, "the message goes away");
    fake::command("lumengrid/settings"); frames(3);
    std::string p = slurp(dir + "LumenGrid_prefs.txt"); p.replace(p.find("traffic 0.70"), 12, "traffic 1.11"); spit(dir + "LumenGrid_prefs.txt", p);
    more(2); is("traffic", "1.11"); page(1); applied(); is("traffic", "1.11");
    // Updates
    t_web = "{\"tag_name\": \"v1.3\"}"; more(3); wait(0.3); picture("up-to-date"); check(there("ok"), "says it is up to date"); click("ok");
    t_web = ""; more(3); wait(0.3); check(there("ok"), "says it could not check"); click("ok");
    t_web = "{\"tag_name\": \"v9.1\"}"; more(3); wait(0.3); picture("update"); check(there("download") && there("skip"), "tells about a new version");
    check(there("news_open"), "and shows the card");
    click("later"); check(!there("skip"), "Later closes it");
    t_opened.clear(); click("news_open"); check(t_opened.find("forums") != std::string::npos, "card opens the page");
    click("news_x"); is("skip_version", "9.1"); frames(3);
    // Commands
    page(1); const int before = (int)std::lround(std::atof(pref("brightness").c_str()) * 100);
    fake::command("lumengrid/brightness_up"); wait(1.0);
    check(std::abs(std::lround(std::atof(pref("brightness").c_str()) * 100) - (std::lround(before / 5.0) * 5 + 10)) <= 5, "brightness command");
    fake::command("lumengrid/fade_low_toggle"); is("fade_low", "1");
    fake::command("lumengrid/next_preset"); fake::command("lumengrid/previous_preset"); frames(3);
    fake::command("lumengrid/reload_settings"); fake::command("lumengrid/toggle"); fake::command("lumengrid/toggle");
}

void window_itself() {
    // Clicks and the wheel stay in the window
    fake::sim_clicks = 0; point("nav1"); press(); fake::wheel(2); frames(2); check(fake::sim_clicks == 0, "clicks do not reach the sim");
    // Drag, close, open: same place, also after a restart
    point("drag", 0.6f, 0.2f);
    const fake::Geo g0 = spots["drag"].g;
    int mx = g0.l + (int)(spots["drag"].r.x0 + spots["drag"].r.w() * 0.6f / fake::cfg.scale), my = g0.t - 10;
    fake::mouse(mx, my); frames(2); fake::button(true); frames(2); fake::mouse(mx + 40, my - 25); frames(2); fake::button(false); frames(3);
    there("drag");
    const fake::Geo g1 = spots["drag"].g;
    check(g1.l == g0.l + 40 && g1.t == g0.t - 25, "dragging the top moves it");
    click("close"); check(fake::windows_visible() == 0, "the X closes it");
    frames(1); check(fake::draw_calls == 0, "nothing is drawn while closed");
    fake::command("lumengrid/settings"); frames(3); there("drag");
    check(spots["drag"].g.l == g1.l && spots["drag"].g.t == g1.t, "it opens where it was");
    // A typed text box loses the keyboard when the sim is clicked
    page(6); click("save_name"); type("abc"); check(fake::keyboard_taken(), "typing");
    fake::mouse(2, 2); frames(2); fake::button(true); frames(2); fake::button(false); frames(3);
    check(!fake::keyboard_taken(), "a click in the sim gives the keyboard back"); frames(5); check(!fake::keyboard_taken(), "and it stays there");
    click("save_name"); click("close"); check(!fake::keyboard_taken(), "closing gives the keyboard back");
    // Off-screen (another monitor is gone): comes back fully visible
    std::string s = slurp(dir + "LumenGrid_window.txt");
    check(s.find("window ") != std::string::npos, "place is remembered in its own file");
    fake::cfg.monitors = {{0, fake::cfg.h, fake::cfg.w, 0}, {fake::cfg.w, 900, fake::cfg.w + 1000, 100}};
    fake::mouse(fake::cfg.w + 500, 500);
    fake::command("lumengrid/settings"); frames(3); there("drag");
    check(spots["drag"].g.l == g1.l, "full screen on two monitors: stays where it was");
    click("close"); fake::cfg.monitors.clear();
    // VR
    fake::command("lumengrid/settings"); frames(3);
    fake::set("sim/graphics/VR/enabled", 1); XPluginReceiveMessage(0, XPLM_MSG_ENTERED_VR, nullptr); frames(4); there("drag");
    check(spots["drag"].g.vr, "it follows into VR");
    page(1); check(there("bright"), "and works there");
    fake::set("sim/graphics/VR/enabled", 0); XPluginReceiveMessage(0, XPLM_MSG_EXITING_VR, nullptr); frames(4); there("drag");
    check(!spots["drag"].g.vr && spots["drag"].g.l == g1.l, "and back out");
    // A window of its own
    click("more"); click("more_menu/item4"); frames(4); there("drag"); check(spots["drag"].g.popped, "moves out of X-Plane");
    click("more"); click("more_menu/item4"); frames(4); there("drag"); check(!spots["drag"].g.popped, "and back in");
}
// The invitation to Discord comes once, and never again: not in the next session, not with a new LumenGrid folder, not after a
// reset of X-Plane's preferences, and not at all where that could not be noted.
const char* const kOnce = "LumenGrid_once.txt";
fs::path prefs_folder;
bool invited(double s) {  // does it come within this time?
    const auto t = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count() < s) { wait(0.1); if (fake::windows_visible() || fake::widgets_made) return true; }
    return false;
}
void first_time() {
    check(!fs::exists(prefs_folder / kOnce) && !fs::exists(fs::u8path(dir + kOnce)), "nothing is noted before");
    check(invited(20) && there("join") && fake::windows_visible() == 1, "the invitation comes by itself");
    check(fs::exists(prefs_folder / kOnce) && fs::exists(fs::u8path(dir + kOnce)), "noted in both places while it is still open");
    picture("invite" + std::to_string((int)(fake::cfg.scale * 100)));
    t_opened.clear();
    if (fake::cfg.scale == 1) { click("join"); check(t_opened == "https://discord.gg/2kNsJ7TdMa", "the button opens the Discord: " + t_opened); }
    else { click("no"); check(t_opened.empty(), "No thanks opens nothing"); }
    check(fake::windows_visible() == 0, "it closes");
    check(!invited(10), "it does not come back in this session");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    std::string mode = argv[3];
    fs::path root = fs::absolute(fs::path(argv[1])) / ("settings_" + mode + (argc > 4 ? argv[4] : ""));
    std::error_code ec;
    if (mode == "later") {  // another session in an X-Plane folder that is there: test_settings <X-Plane folder> <fonts> later <UI size>
        root = fs::absolute(fs::path(argv[1]));
        dir = (root / "Resources/plugins/LumenGrid").u8string() + "/";
        for (char& c : dir) if (c == '\\') c = '/';
        fake::cfg.w = 1100; fake::cfg.h = 740; fake::cfg.echo = fake::cfg.paint = false;
        fake::cfg.plugin_path = dir + "win_x64/LumenGrid.xpl"; fake::cfg.system_path = root.u8string() + "/";
        fake::begin();
        char a[256], b[256], c[256];
        check(XPluginStart(a, b, c) == 1, "plugin starts");
        XPluginEnable();
        check(!invited(12), root.filename().u8string() + ": the invitation does not come again");
        check(fake::log_text.find("scenery packs") != std::string::npos, "the scenery was known, so it had its chance");
        XPluginDisable(); XPluginStop();
        return fails ? 1 : 0;
    }
    fs::remove_all(root, ec);
    const fs::path plug = root / "Resources/plugins/LumenGrid";
    fs::create_directories(plug / "win_x64"); fs::create_directories(plug / "presets");
    fs::create_directories(root / "Global Scenery/Global Airports/Earth nav data");
    fs::copy(argv[2], plug / "fonts", fs::copy_options::recursive);
    // Two airports: TEST and TST2
    spit((root / "Global Scenery/Global Airports/Earth nav data/apt.dat").u8string(),
         "I\n1200 test\n\n1 10 0 0 TEST Test one\n1302 datum_lat 10.0\n1302 datum_lon 20.0\n100 30 1 0 0.25 0 2 1 09 10.0 20.0 0 0 2 0 0 0 27 10.0 20.03 0 0 2 0 0 0\n\n"
         "1 10 0 0 TST2 Test two\n1302 datum_lat 11.0\n1302 datum_lon 20.0\n100 30 1 0 0.25 0 2 1 09 11.0 20.0 0 0 2 0 0 0 27 11.0 20.03 0 0 2 0 0 0\n99\n");
    dir = plug.u8string() + "/";
    for (char& c : dir) if (c == '\\') c = '/';
    // A settings file written by 1.2.1
    const std::string old = "LumenGrid preset: current\nbrightness 0.80\nrange_km 0\ntraffic 0.70\nhouses 0.70\nextras 1.00\nmotorway -1\ncountry -1\nfade_low 0\nlamp_color 0.00\nhigh_alt_dim 0.00\n"
                            "late_night 1\nquality 3\nmerge_boost 0.00\nfps_target 0\noff_near -\nupdate_check 1\nskip_version -\n";
    if (mode != "fresh") spit(dir + "LumenGrid_prefs.txt", old);
    prefs_folder = root / "Output/preferences";
    fs::create_directories(prefs_folder);
    if (mode != "invite") spit(dir + kOnce, "seen\n");  // the other parts look at other windows
    fake::cfg.scale = argc > 4 ? (float)std::atof(argv[4]) : 1.0f;
    fake::cfg.w = 1100; fake::cfg.h = 740;
    fake::cfg.echo = fake::cfg.paint = false;
    fake::cfg.plugin_path = dir + "win_x64/LumenGrid.xpl";
    fake::cfg.system_path = root.u8string() + "/";
    if (mode == "old") { fake::cfg.sdk = 430; fake::cfg.build = 124300; fake::cfg.panel_graphics = false; }
    fake::begin();
    ui::g_hit_probe = probe;
    char a[256], b[256], c[256];
    check(XPluginStart(a, b, c) == 1, "plugin starts");
    XPluginEnable();
    wait(0.5);
    check(fake::windows_visible() == 0, "no window opens by itself");
    if (mode == "invite") first_time();
    else if (mode == "refused" || mode == "undrawn") {  // the old window must open instead, with the reason in the log
        (mode == "refused" ? fake::refuse_windows : fake::never_draw) = true;
        fake::menu("Settings and presets..."); frames(230);
        check(fake::widget_texts.find("LumenGrid settings") != std::string::npos, "the old window opens instead");
        check(fake::log_text.find("the new windows do not work here") != std::string::npos, "the log says why");
        const std::string now_ = slurp(dir + "LumenGrid_prefs.txt");
        check(now_ == old, "settings are untouched: " + now_);
        fake::menu("About LumenGrid 2.1"); fake::command("lumengrid/brightness_up"); frames(5);
    } else {
        fake::menu("Settings and presets..."); frames(4);
        check(fake::windows_visible() == 1, "the settings window opens");
        check(fake::widgets_made == 0, "the old window is not used");
        if (mode == "fresh") check(!there("news_x"), "a new install shows no news");
        else {
            check(slurp(dir + "LumenGrid_prefs.txt") == old, "opening the window changes no setting");
            check(there("news_x"), "after an update the news card shows");
            click("news_open"); frames(3); check(there("tabs/1"), "it opens What's new"); click("ok");
            check(!there("news_x"), "and is gone after that");
            if (mode == "values" || mode == "old") values();
            if (mode == "roads") roads();
            if (mode == "presets") presets();
            if (mode == "menus") windows_and_menus();
            if (mode == "window" || mode == "old") window_itself();
        }
    }
    check(fake::errors == 0, "no X-Plane call is misused");
    XPluginDisable();
    XPluginStop();
    check(fake::live_textures() == 0, "no texture is left behind");
    if (mode == "invite") {
        const char* const cases[] = {"the next session", "a new LumenGrid folder", "preferences reset", "it cannot be noted"};
        std::vector<std::thread> sessions;
        int bad[4] = {};
        for (int i = 0; i < 4; ++i) {
            const fs::path r = root / cases[i], p = r / "Resources/plugins/LumenGrid", o = r / "Output/preferences";
            fs::create_directories(r);
            for (const char* f : {"Resources", "Output", "Global Scenery"}) fs::copy(root / f, r / f, fs::copy_options::recursive);
            if (i == 1) for (const char* f : {kOnce, "LumenGrid_prefs.txt", "LumenGrid_window.txt"}) fs::remove(p / f, ec);
            if (i == 2) fs::remove_all(o, ec), fs::create_directories(o);
            if (i == 3) for (const fs::path& at : {p, o}) { fs::remove(at / kOnce, ec); fs::create_directories(at / (std::string(kOnce) + ".tmp")); }  // a folder where the file would go
            sessions.emplace_back([&, i, r] {
                const std::string q = "\"", line = q + argv[0] + q + " " + q + r.u8string() + q + " " + q + argv[2] + q + " later 1";
#ifdef _WIN32
                bad[i] = std::system((q + line + q).c_str());
#else
                bad[i] = std::system(line.c_str());
#endif
            });
        }
        for (auto& t : sessions) t.join();
        for (int i = 0; i < 4; ++i) check(bad[i] == 0, std::string("not again: ") + cases[i]);
        for (int i : {1, 2}) check(fs::exists(root / cases[i] / "Resources/plugins/LumenGrid" / kOnce) && fs::exists(root / cases[i] / "Output/preferences" / kOnce), std::string("noted in both places again: ") + cases[i]);
        check(!fs::exists(root / cases[3] / "Output/preferences" / kOnce), "the last one really could not be noted");
    } else if (mode != "refused" && mode != "undrawn" && mode != "fresh") check(slurp(dir + "LumenGrid_window.txt").find("seen_version 2.1\n") != std::string::npos, "dismissed news are remembered");
    spit((root / "log.txt").u8string(), fake::log_text);
    std::printf("%s: %d checks, %d failed\n", mode.c_str(), checks, fails);
    return fails ? 1 : 0;
}
