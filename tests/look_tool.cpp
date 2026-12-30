// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Counts and saves what X-Plane would draw: the whole plugin runs in the stand-in (tests/fake_xp), over a real X-Plane
// installation that is only read, and every light is taken from the object files the plugin loads. It knows nothing of the
// plugin's insides, so the same tool measures any version of it.
//   look_tool <work folder> <X-Plane folder> <LumenGrid_prefs.txt> <script> <output folder>
// Script, one command per line (angles in degrees, heights in metres above the sea):
//   origin LAT LON                       first: where the local coordinates start
//   craft LAT LON ALT AGL                the aircraft
//   cam LAT LON ALT HDG PITCH ROLL FOV   the camera
//   quality 0..3                         before the first settle
//   size WIDTH HEIGHT                    of X-Plane's window; 1920 x 1080 without it
//   settle SECONDS                       run until nothing changes any more
//   count NAME                           one line of numbers, and NAME.lights for look_cmp
//   fly HDG SPEED SECONDS                aircraft and camera together, 20 frames a second
//   go SECONDS LAT LON ALT HDG PITCH ROLL FOV  the camera glides there, the aircraft stays
//   orbit RADIUS SPEED SECONDS LOW HIGH [FROM]  the camera around the aircraft, between two heights, from second FROM on
#include <XPLMPlugin.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

#include "common/geo.h"
#include "common/platform.h"
#include "fake_xp/fake_xplm.h"
#include "look_sim.h"

namespace lg { void stream_no_invite(); bool stream_at_rest(); }  // spike_stream.cpp: nothing left to read, write or load

namespace fs = std::filesystem;
using namespace lg;
extern "C" {
int XPluginStart(char*, char*, char*);
int XPluginEnable(void);
void XPluginDisable(void);
void XPluginStop(void);
}
namespace plat {  // nothing outside: no web, no clipboard, no windows of the system
bool clipboard_set(const std::string&) { return true; }
bool clipboard_get(std::string&) { return false; }
void open_external(const std::string&) {}
std::string https_get(const char*, const char*, const char*) { return ""; }
}  // namespace plat

namespace {
struct Pose { double lat = 0, lon = 0, alt = 0, hdg = 0, pitch = 0, roll = 0, fov = 60; };
Pose g_cam, g_craft;
double g_agl = 0, g_lat0 = 0, g_lon0 = 0;
geo::Vec3 local(double la, double lo, double al) {
    geo::Vec3 e, n, u;
    geo::enu_axes(g_lat0, g_lon0, e, n, u);
    const geo::Vec3 d = geo::to_ecef(la, lo, al) - geo::to_ecef(g_lat0, g_lon0, 0);
    return {d.dot(e), d.dot(u), -d.dot(n)};
}
int g_win_w = 1920, g_win_h = 1080;
void tell() {
    const geo::Vec3 c = local(g_cam.lat, g_cam.lon, g_cam.alt), a = local(g_craft.lat, g_craft.lon, g_craft.alt);
    fake::set("sim/graphics/view/view_x", c.x); fake::set("sim/graphics/view/view_y", c.y); fake::set("sim/graphics/view/view_z", c.z);
    fake::set("sim/graphics/view/view_heading", g_cam.hdg); fake::set("sim/graphics/view/view_pitch", g_cam.pitch); fake::set("sim/graphics/view/view_roll", g_cam.roll);
    fake::set("sim/graphics/view/field_of_view_deg", g_cam.fov);
    fake::set("sim/graphics/view/window_width", g_win_w); fake::set("sim/graphics/view/window_height", g_win_h);
    fake::set("sim/flightmodel/position/local_x", a.x); fake::set("sim/flightmodel/position/local_y", a.y); fake::set("sim/flightmodel/position/local_z", a.z);
    fake::set("sim/flightmodel/position/y_agl", g_agl);
    fake::set("sim/flightmodel/position/latitude", g_craft.lat); fake::set("sim/flightmodel/position/longitude", g_craft.lon); fake::set("sim/flightmodel/position/elevation", g_craft.alt);
}
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
double g_ms = 0, g_ms_max = 0;
int g_frames = 0;
void frame(double length) {
    const double t = now(), r = fake::read_ms;
    fake::frame();
    const double ms = (now() - t) * 1000 - (fake::read_ms - r);  // without the stand-in's own reading
    g_ms += ms; g_ms_max = std::max(g_ms_max, ms); ++g_frames;
    const double left = length - (now() - t);
    if (left > 0) std::this_thread::sleep_for(std::chrono::duration<double>(left));
}
size_t all_calls() { return fake::calls.load + fake::calls.unload + fake::calls.create + fake::calls.destroy; }
struct Record { float x, y, z, cd;  // east, north, up
    uint8_t r, g, b, pad; };
struct Count {
    sim::Camera cam;
    geo::Vec3 at;
    std::vector<Record> out;
    std::vector<const void*> inst;
    std::map<std::string, size_t> why;  // hidden lights by dataref
    size_t shown = 0, hidden = 0, on_screen = 0, hidden_on_screen = 0, km[8] = {};
    const void* last = nullptr;
    size_t last_n = 0, last_in = 0, in_view = 0, held_in_view = 0;
    void close() { if (last_in) { ++in_view; held_in_view += last_n; } last_n = last_in = 0; }
};
void one_light(const fake::LightCall& l, void* ref) {
    Count& c = *(Count*)ref;
    if (l.inst != c.last) { c.close(); c.last = l.inst; }
    double sx, sy, d;
    const bool in = c.cam.project(l.x, -l.z, l.y, sx, sy, d) && sx >= 0 && sy >= 0 && sx < c.cam.W && sy < c.cam.H;
    ++c.last_n; c.last_in += in;
    if (l.hidden_by) { ++c.hidden; c.hidden_on_screen += in; ++c.why[l.hidden_by]; return; }
    ++c.shown;
    if (in) {
        ++c.on_screen;
        const double e[7] = {4e3, 1e4, 2.1e4, 4e4, 8e4, 1.5e5, 1e9};
        int k = 0;
        while (d > e[k]) ++k;
        ++c.km[k];
    }
    c.out.push_back({(float)l.x, (float)-l.z, (float)l.y, l.cd, l.r, l.g, l.b, 0});
}
void count(const std::string& name, const std::string& out) {
    Count c;
    const geo::Vec3 p = local(g_cam.lat, g_cam.lon, g_cam.alt);
    // A camera's heading is against true north where it is; the local axes point north at the origin.
    geo::Vec3 e0, n0, u0, e1, n1, u1;
    geo::enu_axes(g_lat0, g_lon0, e0, n0, u0); geo::enu_axes(g_cam.lat, g_cam.lon, e1, n1, u1);
    c.cam.x = p.x; c.cam.y = -p.z; c.cam.z = p.y;
    c.cam.hdg = g_cam.hdg; c.cam.pitch = g_cam.pitch; c.cam.roll = g_cam.roll; c.cam.fov = g_cam.fov;
    c.cam.set();
    std::vector<fake::DrawnInstance> list;
    fake::each_light(one_light, &c, &list);
    c.close();
    size_t blocks = 0, loaded_lights = 0;
    for (const auto& i : list) blocks += i.blocks;
    const size_t loaded = fake::objects_loaded(&loaded_lights);
    double res = 0, priv = 0, used = 0;
    plat::process_mem_mb(res, priv);
#ifdef _WIN32
    HEAP_SUMMARY heap{sizeof heap};
    if (HeapSummary(GetProcessHeap(), 0, &heap)) used = heap.cbAllocated / 1048576.0;
#endif
    std::printf("%-14s on screen %7zu | held %7zu hidden %7zu (on screen %6zu) | instances %4zu, in view %3zu with %7zu | blocks %5zu | loaded %4zu objects %7zu lights | km 4/10/21/40/80/150/+:",
                name.c_str(), c.on_screen, c.shown, c.hidden, c.hidden_on_screen, list.size(), c.in_view, c.held_in_view, blocks, loaded, loaded_lights);
    for (int k = 0; k < 7; ++k) std::printf(" %zu", c.km[k]);
    std::printf(" | hidden by");
    for (const auto& w : c.why) std::printf(" %s %zu", w.first.substr(w.first.find_last_of('/') + 1).c_str(), w.second);
    std::printf(" | calls so far: load %zu create %zu | %.0f MB, in use %.0f\n", fake::calls.load, fake::calls.create, priv, used);
    std::ofstream f(out + "/" + name + ".lights", std::ios::binary);
    const double head[9] = {c.cam.x, c.cam.y, c.cam.z, c.cam.hdg, c.cam.pitch, c.cam.roll, c.cam.fov, g_lat0, g_lon0};
    f.write((const char*)head, sizeof head);
    f.write((const char*)c.out.data(), (std::streamsize)(c.out.size() * sizeof(Record)));
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 6) { std::printf("usage: see the top of tests/look_tool.cpp\n"); return 2; }
    const fs::path root = fs::absolute(argv[1]), plug = root / "Resources/plugins/LumenGrid";
    const std::string out = argv[5];
    fs::create_directories(plug / "win_x64"); fs::create_directories(plug / "presets"); fs::create_directories(plug / "cache");
    fs::create_directories(out);
    std::ifstream f(argv[4]);
    std::string line, prefs;
    { std::ifstream p(argv[3]); prefs.assign(std::istreambuf_iterator<char>(p), {}); }
    bool started = false;
    auto start = [&] {
        if (started) return;
        started = true;
        std::ofstream(plug / "LumenGrid_prefs.txt") << prefs;
        fake::cfg.echo = fake::cfg.paint = false;
        fake::cfg.read_objects = true;
        fake::cfg.plugin_path = (plug / "win_x64/LumenGrid.xpl").u8string();
        fake::cfg.system_path = std::string(argv[2]) + "/";
        fake::cfg.lat0 = g_lat0; fake::cfg.lon0 = g_lon0;
        fake::cfg.load_frames = 1;
        fake::cfg.create_us = 130;
        fake::begin();
        fake::set("sim/graphics/scenery/sun_pitch_degrees", -79); fake::set("sim/graphics/scenery/percent_lights_on", 1);
        fake::set("sim/time/local_time_sec", 23 * 3600 + 50 * 60); fake::set("sim/graphics/view/visibility_effective_m", 100000);
        tell();
        char a[256], b[256], c[256];
        XPluginStart(a, b, c);
        lg::stream_no_invite();
        XPluginEnable();
    };
    auto calls_from = fake::calls;
    auto part = [&](const char* what, double s) {
        std::printf("%-14s %5.1f s: files loaded %5.1f/s, created %5.1f/s, plugin %.2f ms a frame, worst %.1f\n", what, s, (fake::calls.load - calls_from.load) / s, (fake::calls.create - calls_from.create) / s, g_ms / std::max(1, g_frames), g_ms_max);
        std::fflush(stdout);
    };
    auto begin_part = [&] { calls_from = fake::calls; g_ms = g_ms_max = 0; g_frames = 0; };
    while (std::getline(f, line)) {
        std::istringstream is(line);
        std::string cmd, name;
        if (!(is >> cmd) || cmd[0] == '#') continue;
        if (cmd == "origin") is >> g_lat0 >> g_lon0;
        else if (cmd == "craft") { is >> g_craft.lat >> g_craft.lon >> g_craft.alt >> g_agl; if (started) tell(); }
        else if (cmd == "cam") { is >> g_cam.lat >> g_cam.lon >> g_cam.alt >> g_cam.hdg >> g_cam.pitch >> g_cam.roll >> g_cam.fov; if (started) tell(); }
        else if (cmd == "size") { is >> g_win_w >> g_win_h; tell(); }
        else if (cmd == "quality") {
            int q = 3;
            is >> q;
            const size_t i = prefs.find("quality ");
            if (i != std::string::npos) prefs[i + 8] = (char)('0' + q);
        } else if (cmd == "settle") {
            start();
            double most = 60;
            is >> most;
            begin_part();
            const double t0 = now();
            double quiet = now();
            size_t seen = all_calls();
            while (now() - t0 < most && now() - quiet < 4) {
                frame(0.012);
                if (all_calls() != seen || fake::instances == 0 || !lg::stream_at_rest()) { seen = all_calls(); quiet = now(); }
            }
            part(now() - t0 < most ? "settled" : "NOT settled", now() - t0);
        } else if (cmd == "count") { is >> name; count(name, out); std::fflush(stdout); }
        else if (cmd == "fly") {
            double h = 0, v = 0, s = 0;
            is >> h >> v >> s;
            begin_part();
            for (int i = 0; i < (int)(s * 20); ++i) {
                const double dn = v * 0.05 * std::cos(h * geo::kDeg) / 111000, de = v * 0.05 * std::sin(h * geo::kDeg) / (111320 * std::cos(g_craft.lat * geo::kDeg));
                g_craft.lat += dn; g_craft.lon += de; g_cam.lat += dn; g_cam.lon += de;
                tell(); frame(0.05);
            }
            part("fly", s);
        } else if (cmd == "go") {  // the camera glides to a new place, the aircraft stays: seconds, then as in "cam"
            double t = 0;
            Pose to = g_cam;
            const Pose from = g_cam;
            is >> t >> to.lat >> to.lon >> to.alt >> to.hdg >> to.pitch >> to.roll >> to.fov;
            begin_part();
            const int n = std::max(1, (int)(t * 20));
            for (int i = 1; i <= n; ++i) {
                const double k = (double)i / n, w = k * k * (3 - 2 * k);
                g_cam.lat = from.lat + (to.lat - from.lat) * w; g_cam.lon = from.lon + (to.lon - from.lon) * w; g_cam.alt = from.alt + (to.alt - from.alt) * w;
                g_cam.hdg = from.hdg + std::remainder(to.hdg - from.hdg, 360.0) * w; g_cam.pitch = from.pitch + (to.pitch - from.pitch) * w;
                g_cam.roll = to.roll; g_cam.fov = to.fov;
                tell(); frame(0.05);
            }
            part("go", t);
        } else if (cmd == "orbit") {
            double r = 0, v = 0, s = 0, lo = 0, hi = 0, from = 0;
            is >> r >> v >> s >> lo >> hi >> from;
            begin_part();
            const int n = (int)(s * 20);
            for (int i = 0; i < n; ++i) {
                const double w = v * (from + 0.05 * i) / r;
                g_cam.lat = g_craft.lat + r * std::cos(w) / 111000; g_cam.lon = g_craft.lon + r * std::sin(w) / (111320 * std::cos(g_craft.lat * geo::kDeg));
                g_cam.alt = lo + (hi - lo) * (0.5 - 0.5 * std::cos(w * 3));
                g_cam.hdg = w / geo::kDeg + 180;
                tell(); frame(0.05);
            }
            part("orbit", s);
        } else { std::printf("unknown command %s\n", cmd.c_str()); return 2; }
    }
    XPluginDisable();
    XPluginStop();
    std::ofstream(root / "log.txt") << fake::log_text;
    std::error_code ec;
    fs::remove_all(plug / "generated", ec);
    if (fake::errors) std::printf("%d X-Plane calls misused\n", fake::errors);
    return fake::errors != 0;
}
