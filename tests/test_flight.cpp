// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// The whole plugin in the stand-in for X-Plane, flown in real time with a camera that moves as an outside view does: do
// the far lights stay where they belong on screen in every frame, and does every piece have the strength it should have?
//   test_flight <work folder>                                              a made-up town, limits checked (a ctest)
//   test_flight <work folder> <X-Plane folder> [LumenGrid_prefs.txt]       Los Angeles from a real installation (only
//                                                                          read), numbers only
#include "../src/spike/spike_stream.cpp"

#include <filesystem>
#include <fstream>

#include "fake_xp/fake_xplm.h"
#include "lamps/streets.h"
#include "lamp_film.h"

namespace fs = std::filesystem;
// Nothing outside: no web, no clipboard, no windows of the system.
namespace plat {
bool clipboard_set(const std::string&) { return true; }
bool clipboard_get(std::string&) { return false; }
void open_external(const std::string&) {}
std::string https_get(const char*, const char*, const char*) { return ""; }
}  // namespace plat

namespace {
constexpr double kFps = 12, kFrame = 1 / kFps, kFrameLoading = 1 / 120.0;  // 12 FPS: a user's flight over Los Angeles (12-16)
constexpr double kSettle = 1.5;  // seconds after a jump of the camera until the pieces must be right again
// off_m: how far the lights are from their real place; off_px: the same on screen, seen from where the camera is one frame
// after the plugin was told (X-Plane moves it later in the frame); late: over half a pixel; wrong: too bright or dim, by over...
struct Look { double off_m = 0, off_px = 0; size_t lights = 0, late = 0, wrong[3] = {}; size_t lean = 0, stray = 0; };  // lean: lights of lean files; stray: of those that are not for this place
constexpr double kWrong[3] = {1.2, 1.35, 1.7};

// The light of the piece's side-street lamps, as a multiple of the lamp alone (far_look.h): as shown, and as it should be.
double shown_glow(const Cell& c, const FarShown& s, const float* value, double* want) {
    const spike::FarView v = far_view(c);
    float b[4];
    cell_box(c, b);
    double has = 0;
    *want = 0;
    for (int i = 0; i < 4; ++i) {
        const Corner k = corner(v, b, i);
        const double p = spike::glow_share(k.d, g_ground_mid), on = s.states == kBothStates ? value[3 + i] : s.states == spike::kGlowFar ? 1 : 0;
        *want += spike::glow_near(k.d, k.down) * (1 - p) + spike::glow_far(k.d, k.down) * p;
        if (c.cur == kLeanBand && !s.states) has += c.lean->now.lit[i];  // one strength: what it was written for
        else has += s.near_t[i] * (1 - on) + s.far_t[i] * on;
    }
    return has;
}
Look look(double fov, const Vec3& next) {
    Look o;
    const double focal = 960 / std::tan(fov * geo::kDeg / 2);
    auto one = [&](const Cell& c, XPLMInstanceRef inst, const XPLMDrawInfoDouble_t& pose, const FarShown& s, size_t lights) {
        const fake::Placed& p = fake::placed(inst);
        const Vec3 real{pose.x, pose.y, pose.z}, a = Vec3{p.x, p.y, p.z} - next, b = real - next, d = a - b;
        const double la = std::sqrt(a.dot(a)), lb = std::sqrt(b.dot(b)), m = std::sqrt(d.dot(d));
        const double px = m > 0 ? std::sqrt(std::max(0.0, 2 - 2 * a.dot(b) / (la * lb))) * focal : 0;
        o.off_m = std::max(o.off_m, m);
        double want;
        const double has = shown_glow(c, s, p.value, &want);
        o.off_px = std::max(o.off_px, px);
        o.lights += lights;
        if (px > 0.5) o.late += lights;
        for (int k = 0; k < 3; ++k) if (std::max(has / want, want / has) > kWrong[k]) o.wrong[k] += lights;
    };
    for (int ci : g_live) {
        const Cell& c = g_cells[ci];
        if (!c.inst || !is_far(c.cur) || c.hidden) continue;
        if (c.cur == kLeanBand) { o.lean += c.held_n; if (lean_off(c.lean->now, g_cam_ecef) > 2 * kLeanOff) o.stray += c.held_n; }
        one(c, c.inst, c.pose, c.cur == kLeanBand ? c.lean->shown : c.far_now, c.held_n * std::min<int>(c.fade_step, kFadeSteps) / kFadeSteps);
    }
    for (const Dissolve& d : g_dissolves)
        for (const Ghost& g : d.out)
            if (g_cells[g.cell].gen == g.gen && g.far_now.states) one(g_cells[g.cell], g.inst, g.pose, g.far_now, g.held * (kFadeSteps - d.step) / kFadeSteps);
    return o;
}

int fails = 0;
void check(bool ok, const char* what) { if (!ok) { ++fails; std::printf("  FAIL: %s\n", what); } }

// 28 x 28 km: a side street every 100 m both ways with a lamp every 33 m, every 16th a main road, every 64th a motorway.
spike::CachedTile town(int lat, int lon) {
    auto low = [](int v, int most) { int k = 0; while (k < most && !(v >> k & 1)) ++k; return k; };
    spike::CachedTile t;
    const double ky = 110574, kx = 111320 * std::cos((lat + 0.5) * geo::kDeg);
    for (int ns = 0; ns < 2; ++ns)
        for (int s = 0; s < 280; ++s) {
            const int road = s % 64 == 32 ? 3 : s % 16 == 8 ? 2 : 1, rank = low(s ^ 21, 7);
            for (int i = 0; i < 840; ++i) {
                const double a = s * 100.0 - 14000, b = i * 33.3 - 14000;
                lamps::RoadLamp l{lat + 0.5 + (ns ? b : a) / ky, lon + 0.5 + (ns ? a : b) / kx, 9.0f, (uint8_t)(road == 3 ? 1 : 0), (uint8_t)(s % 5 == 0 ? 0 : 2), 1, 0};
                l.road = (uint8_t)road; l.dir = ns ? 0 : 128; l.step = (uint8_t)(1 + low(i ^ 11, 9));
                l.gap = lamps::gap_code(road == 3 ? 6400.0 * (1 + s / 64) : road == 2 ? 1600.0 * (1 << (s / 16 % 4)) : 100.0 * (1 << rank));
                l.block = lamps::gap_code(100);
                t.lamps.push_back(l);
                t.ground.push_back(30);
            }
        }
    t.road_km = 2 * 280 * 28;
    return t;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const bool real = argc > 2;
    const fs::path root = fs::absolute(argv[1]), plug = root / "Resources/plugins/LumenGrid";
    std::error_code ec;
    if (fs::exists(root) && !fs::exists(root / "made_by_test_flight")) { std::printf("%s is not a folder of this test\n", argv[1]); return 2; }
    fs::remove_all(root, ec);
    fs::create_directories(plug / "win_x64"); fs::create_directories(plug / "presets"); fs::create_directories(plug / "cache");
    std::ofstream(root / "made_by_test_flight") << "1\n";
    if (argc > 3) fs::copy_file(argv[3], plug / "LumenGrid_prefs.txt");
    else std::ofstream(plug / "LumenGrid_prefs.txt") << "LumenGrid preset: current\nbrightness 0.80\nrange_km 0\ntraffic 0.70\nhouses 0.70\nextras 1.00\nmotorway -1\ncountry -1\nlate_night 1\n"
                                                        "quality 3\nmerge_boost 0.25\nfps_target 0\noff_near -\nupdate_check 0\nskip_version -\n";
    fake::cfg.echo = fake::cfg.paint = false;
    fake::cfg.plugin_path = (plug / "win_x64/LumenGrid.xpl").u8string();
    fake::cfg.system_path = real ? std::string(argv[2]) + "/" : root.u8string() + "/";
    fake::cfg.lat0 = real ? 33.94 : 50.5; fake::cfg.lon0 = real ? -118.40 : 8.5;
    fake::cfg.load_frames = 1;  // as in the sim: a user's log shows up to 21 files a frame at 12 FPS (254 a second)
    fake::cfg.loads_a_frame = 21;
    fake::begin();
    fake::load_asked = film::loaded;
    auto cam = [](double x, double y, double z) {
        fake::set("sim/graphics/view/view_x", x); fake::set("sim/graphics/view/view_y", y); fake::set("sim/graphics/view/view_z", z);
    };
    const double ph = 7650;
    fake::set("sim/flightmodel/position/local_y", ph);
    fake::set("sim/flightmodel/position/y_agl", ph);
    fake::set("sim/graphics/scenery/sun_pitch_degrees", -30); fake::set("sim/graphics/scenery/percent_lights_on", 1);
    fake::set("sim/time/local_time_sec", 22 * 3600); fake::set("sim/graphics/view/visibility_effective_m", 100000);
    double fov = 83;
    fake::set("sim/graphics/view/field_of_view_deg", fov);
    cam(0, ph, 0);
    char a[256], b[256], c[256];
    check(XPluginStart(a, b, c) == 1, "plugin starts");
    XPluginEnable();
    for (int i = 0; i < 4000 && !g_scenery_ready; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(g_scenery_ready, "the scenery is read");
    if (!real) {
        const int la = 50, lo = 8;
        TileWork w;
        w.lat = la; w.lon = lo; w.opt = g_set.opt;
        const spike::CachedTile t = town(la, lo);
        const std::string key = tile_cache_key(w, true);
        check(spike::cache_save(g_cache_dir + spike::cache_file_name(la, lo, key), key, la, lo, t.lamps, t.ground, t.road_km, {}), "the town is saved");
    }

    using clk = std::chrono::steady_clock;
    auto now = [] { return std::chrono::duration<double>(clk::now().time_since_epoch()).count(); };
    double next = now();
    auto frame = [&](double length) {  // one frame in real time: the workers have as long as in the sim
        const double t = now();
        fake::frame();
        const double ms = (now() - t) * 1000;
        next = std::max(next + length, now() - 0.1);
        const double left = next - now();
        if (left > 0) std::this_thread::sleep_for(std::chrono::duration<double>(left));
        return ms;
    };
    const double t0 = now();
    int calm = 0;
    while (now() - t0 < 45 && calm < 90) { frame(kFrameLoading); calm = stream_idle() && held_lights() > 1000 ? calm + 1 : 0; }
    std::printf("loaded in %.1f s: %zu lights held\n", now() - t0, held_lights());
    check(calm >= 90, "everything loads");

    // Where the camera is, seconds into each part. The aircraft stays at 7,650 m above the middle.
    struct Pose { double x, y, z, fov; };
    struct Part { const char* name; double s; int fast; Pose (*at)(double); double craft = 7650; };  // craft: height of the aircraft
    static const auto orbit = [](double t, double r, double y, double speed, double f) { const double w = t * speed / r; return Pose{r * std::sin(w), y, r * std::cos(w), f}; };
    const Part all[] = {
        {"cruise, 250 m/s", 3, 0, [](double) { return Pose{0, 7650, 0, 83}; }},
        {"outside view swings, 3 km/s", 6, 0, [](double t) { return orbit(t, 6000, 7650, 3000, 83); }},
        {"outside view swings, 9 km/s", 6, 1, [](double t) { return orbit(t, 9000, 8200, 9000, 83); }},
        {"up and down, 4 to 13 km", 6, 1, [](double t) { return Pose{3000, 8500 - 4500 * std::cos(t * 1.8), 3000, 83}; }},
        {"low, 1,500 m, 2 km/s", 6, 1, [](double t) { return orbit(t, 7000, 1530, 2000, 73); }, 40},
        {"zoom, 45 to 100 degrees", 6, 1, [](double t) { return Pose{0, 7650, 9000, 72.5 + 27.5 * std::sin(t * 2.1)}; }},
        {"up and down, 0.8 to 5.8 km", 8, 1, [](double t) { Pose p = orbit(t, 3000, 3300 - 2500 * std::cos(t * 2.4), 1500, 100); return p; }, 40},
        {"standing still after it", 12, 0, [](double) { return Pose{0, 3300, 3000, 100}; }, 40},
    };
    std::vector<Part> parts;  // LG_PARTS=0,3,7: only these, in this order, so two halves can fly at the same time
    if (const char* only = std::getenv("LG_PARTS")) { for (const char* k = only; *k; ++k) if (*k >= '0' && *k < '0' + (int)std::size(all)) parts.push_back(all[*k - '0']); }
    else parts.assign(std::begin(all), std::end(all));
    std::printf("lights off their real place: most, in metres and in pixels one frame later, share over 0.5 px (average / worst frame); glow wrong by 1.2 x, 1.35 x, 1.7 x: share of lights (average / worst frame);\njump: worst frame at 1.35 x in the first %.1f s, not in the others\n", kSettle);
    std::printf("%-28s | %7s %6s %11s | %11s %11s %11s %5s | %6s %6s %8s %7s | %s\n", "part", "metres", "px", "late", "1.2 x", "1.35 x", "1.7 x", "jump", "ms avg", "ms max", "places/f", "files/s", "lights");
    std::vector<size_t> film_from;
    for (const Part& p : parts) {
        const int n = (int)(p.s / kFrame), n0 = (int)(kSettle / kFrame);
        double lean = 0, stray = 0, off = 0, off_m = 0, late = 0, late_max = 0, wrong[3] = {}, wrong_max[3] = {}, ms = 0, ms_max = 0, lights = 0, jump = 0;
        size_t rest0 = 0, why0[5], asks[5] = {};
        const size_t l0 = g_loads_done;
        std::copy(g_why, g_why + 5, why0);
        film_from.push_back(film::frames.size());
        const size_t w0 = g_writes_done, p0 = fake::placements;
        for (int i = 0; i < n; ++i) {
            if (i == n - (int)kFps) rest0 = g_writes_done;
            const Pose v = p.at(i * kFrame);
            const double x = p.name == all[0].name ? 250.0 * i * kFrame : 0;
            fake::set("sim/flightmodel/position/local_x", x);
            fake::set("sim/flightmodel/position/local_y", p.craft);
            fake::set("sim/flightmodel/position/y_agl", p.craft);
            cam(v.x + x, v.y, v.z);
            fake::set("sim/graphics/view/field_of_view_deg", v.fov);
            const double m = frame(kFrame);
            film::shoot();
            for (const LoadReq& q : g_load_reqs) { const Cell& k = g_cells[q.cell]; ++asks[k.hole && g_frame - k.hole <= 8 ? 0 : (k.wait_last && g_frame - k.wait_last <= 8) || (k.soon && g_frame - k.soon <= 8) ? 1 : q.seen ? 2 : k.cur >= 0 ? 3 : 4]; }
            ms += m; ms_max = std::max(ms_max, m);
            const Pose then = p.at((i + 1) * kFrame);
            const Look l = look(v.fov, {then.x + (p.name == all[0].name ? 250.0 * (i + 1) * kFrame : 0), then.y, then.z});
            off = std::max(off, l.off_px);
            off_m = std::max(off_m, l.off_m);
            if (i < n0) { jump = std::max(jump, 100.0 * l.wrong[1] / std::max<size_t>(1, l.lights)); continue; }
            const double pct = 100.0 / std::max<size_t>(1, l.lights), la = pct * l.late;
            lean += pct * l.lean / (n - n0); stray = std::max(stray, pct * l.stray);
            late += la / (n - n0); late_max = std::max(late_max, la);
            for (int k = 0; k < 3; ++k) { wrong[k] += pct * l.wrong[k] / (n - n0); wrong_max[k] = std::max(wrong_max[k], pct * l.wrong[k]); }
            lights += (double)l.lights / (n - n0);
        }
        std::printf("%-28s | %7.1f %6.2f %5.1f/%5.1f | %5.1f/%5.1f %5.1f/%5.1f %5.1f/%5.1f %5.1f | %6.2f %6.2f %8.0f %7.0f | %.0f\n", p.name, off_m, off, late, late_max, wrong[0], wrong_max[0], wrong[1], wrong_max[1], wrong[2], wrong_max[2], jump, ms / n, ms_max, (double)(fake::placements - p0) / n, (g_writes_done - w0) / p.s, lights);

        std::printf("    written again: lamps missing %zu, strength %zu, too many %zu, glow %zu; pieces taking over %zu\n", g_why[0] - why0[0], g_why[1] - why0[1], g_why[2] - why0[2], g_why[3] - why0[3], g_why[4] - why0[4]);
        std::printf("    loads a frame %.1f; waiting to load, average: nothing shown %zu, takes over %zu, seen %zu, other band %zu, ahead %zu\n", (double)(g_loads_done - l0) / n, asks[0] / n, asks[1] / n, asks[2] / n, asks[3] / n, asks[4] / n);
        std::printf("    lean files hold %.0f %% of the lights; at most %.1f %% from one for another place\n", lean, stray);
        const size_t rest_writes = g_writes_done - rest0;  // in the last second
        if (&p == &parts.back()) std::printf("files written in the last second at rest: %zu\n", rest_writes);
        std::fflush(stdout);
        if (!real) {
            if (p.name == all[7].name) check(rest_writes < 5, "a camera at rest: no file is written again");
            check(off_m < 0.01 && off < 0.01, "every light stays at its real place, whatever the camera does");
            const bool easy = !p.fast;  // the camera of a flight, or at rest: nothing to see at all
            check(stray < (easy ? 2 : 12), "a lean file is only shown near the places it is for");
            if (p.name == all[7].name) check(lean > 25, "a camera at rest gets lean files");
            check(easy ? wrong[1] < 2 && wrong_max[1] < 8 : wrong[1] < 15 && wrong_max[2] < 8, "the glow follows the camera");
        }
    }
    std::printf("\nWhat one sees change, lamp by lamp (1 in 8 looked at):\n%-28s | %9s %9s | %5s %5s %5s | %9s | %6s %6s | %s\n", "part", "change/s", "needed", "pops", "again", "over", "flips/s", "dark", "bright", "lamps");
    for (size_t i = 0; i < parts.size(); ++i) {
        const film::Result r = film::watch(film_from[i], i + 1 < parts.size() ? film_from[i + 1] : film::frames.size(), kFps);
        std::printf("%-28s | %7.1f %% %7.1f %% | %5.1f %5.1f %5.1f | %9.2f | %4.1f %% %4.1f %% | %zu\n", parts[i].name, r.change, r.needed, r.pops, r.again, r.over, r.flips, r.dark, r.bright, r.lamps);
        std::fflush(stdout);
        if (real || &parts[i] == &parts[0] || parts[i].name == all[1].name || parts[i].name == all[2].name) continue;  // these take the city to the outside view, once
        check(r.dark < 3, "no block goes without its light");
        check(r.flips < 0.05 && r.change < 4, "the city stays as it is while the camera swings");
    }
    check(fake::errors == 0, "no X-Plane call is misused");
    XPluginDisable();
    XPluginStop();
    std::ofstream(root / "log.txt") << fake::log_text;
    fs::remove_all(plug / "generated", ec);
    std::printf(fails ? "flight: %d FAILED\n" : "flight: all passed\n", fails);
    return fails != 0;
}
