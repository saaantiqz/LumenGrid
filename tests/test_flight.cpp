// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// The whole plugin in the stand-in for X-Plane, flown in real time with a camera that moves as an outside view does: do
// the far lights stay where they belong on screen in every frame, and does every piece have the strength it should have?
//   test_flight <work folder>                                              a made-up town, limits checked (a ctest)
//   test_flight <work folder> <X-Plane folder> [LumenGrid_prefs.txt]       Los Angeles from a real installation (only
//                                                                          read), numbers only
// The plugin's clock is the test's: the computer's own, or for the parts in kFixed one that only goes on from frame to frame.
#include "common/platform.h"
namespace plat { double test_now_us(); }
#define now_us test_now_us
#include "../src/spike/spike_stream.cpp"
#undef now_us

#include <filesystem>
#include <fstream>
#include <new>

#include "fake_xp/fake_xplm.h"
#include "lamps/streets.h"
#include "lamp_film.h"
#include "look_sim.h"

// Memory taken by this thread: the plugin's part of a frame should not take any while nothing changes.
static thread_local size_t t_news = 0;
void* operator new(size_t n) { ++t_news; if (void* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace fs = std::filesystem;
// Parts whose numbers must be the same on every computer, however fast or busy it is: a fixed clock, and the workers finish what
// a frame asks for before the next one. The other parts fly in real time: whether the workers keep up is part of what they check.
constexpr const char* kFixed = "e";
static bool t_fixed = false;
static std::atomic<double> t_clock_us{1e9};
// Nothing outside: no web, no clipboard, no windows of the system.
namespace plat {
double test_now_us() { return t_fixed ? t_clock_us.load() : now_us(); }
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
struct Look { double off_m = 0, off_px = 0; size_t lights = 0, late = 0, wrong[3] = {}; size_t lean = 0, stray = 0, stray_behind = 0, cut = 0; };  // lean: lights of lean files; stray: of those that are not for this place, in the camera's view and outside it; cut: pieces without the lamps the ground hides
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
        if (c.cur == kLeanBand) { o.lean += c.held_n; const LeanFile& f = c.lean->now; o.cut += f.cut; if (lean_stretch(c, f) > 1.25 || (f.cut && cut_off(f.cut_at, f.cut_above, g_cam_ecef) > 1.3)) (in_view(c, 0.1) ? o.stray : o.stray_behind) += c.held_n; }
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
// Three ridges from west to east, 180 to 420 m high, with gaps in them; the town lies between.
std::shared_ptr<const spike::HillTile> ridges() {
    constexpr int N = spike::HillTile::kN;
    auto t = std::make_shared<spike::HillTile>();
    t->low.assign((size_t)N * N, 0);
    for (const auto& [row, high] : {std::pair{150, 420}, {185, 180}, {236, 300}})
        for (int j = 0; j < N; ++j) for (int d = -3; d <= 3; ++d) t->low[(size_t)(row + d) * N + j] = (int16_t)std::max(0.0, high * (1 - std::abs(d) / 4.0) * (0.75 + 0.25 * std::sin(j * 0.21) * std::sin(j * 0.047 + row)));
    return t;
}
size_t hidden_by_hills() {
    size_t n = 0;
    for (size_t i = 0; i < g_cells.size(); ++i) { const Cell& c = g_cells[(int)i]; if (c.alive && !c.dying && c.hill == kBehind && c.cur < 0 && c.want >= 0 && c.stamp > g_walk_t - 1e6) n += c.lights[c.want]; }
    return n;
}
// Lights of pieces that are not shown although no ground hides them from the camera as it is now, and all lights that should be shown.
void unseen_late(size_t& late, size_t& all) {
    static spike::Skyline s;
    s.look(g_hills, g_cam_lat, g_cam_lon, g_cam_alt, g_vis_radius + 20000);
    late = all = 0;
    std::vector<const Node*> st;
    for (auto& [k, t] : g_tiles) if (t.state == T_READY && t.tree->nodes[0].cell >= 0) st.push_back(&t.tree->nodes[0]);
    while (!st.empty()) {
        const Node* n = st.back();
        st.pop_back();
        if (n->sub) { for (const Node& k : n->kids()) st.push_back(&k); continue; }
        const Cell& c = g_cells[n->cell];
        if (c.want < 0) continue;
        const uint32_t lights = c.lights[c.want];
        if (c.cur >= 0) { all += lights; continue; }
        const double q = 1 << c.level, w = std::floor(c.lon * q) / q, e = std::floor(c.lat * q) / q;
        if (s.hides(e, w, e + 1 / q, w + 1 / q, c.top, 0)) continue;
        late += lights; all += lights;
    }
}
// What X-Plane has to draw, read from the light files themselves.
struct Drawn { sim::Camera cam; size_t seen = 0, shown = 0, copies = 0, pieces = 0, blocks = 0; };
Drawn drawn_now(double x, double y, double z, double pitch, double fov) {
    Drawn d;
    d.cam.x = x; d.cam.y = -z; d.cam.z = y; d.cam.pitch = pitch; d.cam.fov = fov;
    d.cam.set();
    std::vector<fake::DrawnInstance> list;
    fake::each_light([](const fake::LightCall& l, void* ref) {
        Drawn& o = *(Drawn*)ref;
        if (l.hidden_by) { ++o.copies; return; }
        ++o.shown;
        double sx, sy, dist;
        o.seen += o.cam.project(l.x, -l.z, l.y, sx, sy, dist) && sx >= 0 && sy >= 0 && sx < o.cam.W && sy < o.cam.H;
    }, &d, &list);
    d.pieces = list.size();
    for (const auto& i : list) d.blocks += i.blocks;
    return d;
}
// The light the far pieces in view show, as a multiple of what they should show from here (2.0's look: far_lights for the view
// as it is). In 2.0 testing a lean file written for a place further on was up to four times too dark, with every strength right.
struct Shine { double all = 0, low = 1e9, high = 0; int pieces = 0, off = 0; };
Shine shine_now() {
    std::map<const void*, double> has;
    auto light = [](float cd) { return std::pow((double)cd, 1 / 1.4); };
    fake::each_light([](const fake::LightCall& l, void* ref) { if (!l.hidden_by) (*(std::map<const void*, double>*)ref)[l.inst] += std::pow((double)l.cd, 1 / 1.4); }, &has);
    Shine s;
    double sum = 0, want_sum = 0;
    for (int ci : g_live) {
        const Cell& c = g_cells[ci];
        if (!c.inst || !is_far(c.cur) || c.hidden || c.fade_step != 255 || c.ghosts || c.lights[c.cur] < 40 || !in_view(c, 0)) continue;
        spike::FarView v = full_view(c);
        v.states = spike::glow_states(c.near_m, c.near_m + 2 * c.radius, g_ground_mid);
        std::vector<spike::LodLight> out;
        spike::far_lights(spike::piece_lights(*c.src), v, out);
        float b[4];
        cell_box(c, b);
        FarShown f;
        f.states = v.states;
        for (int i = 0; i < 4; ++i) spike::glow_range(v, b[i & 1], b[2 + (i >> 1)], &f.near_t[i], &f.far_t[i]);
        glow_shares(c, f);
        double want = 0;
        for (const auto& l : out) want += light((l.cd_far > 0 && f.share[spike::glow_corner(l, b)] > spike::glow_on(l) ? l.cd_far : l.cd) * g_cd_scale.load());
        const double k = has[c.inst] / std::max(want, 1e-9);
        sum += has[c.inst]; want_sum += want;
        s.low = std::min(s.low, k); s.high = std::max(s.high, k);
        ++s.pieces;
        s.off += k < 0.8 || k > 1.25;
    }
    s.all = sum / std::max(want_sum, 1e-9);
    return s;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const bool real = argc > 2;
    const char* only = std::getenv("LG_PARTS");  // 0,3,7: only these, in this order, so two halves can fly at the same time
    const bool ridge = only && std::strpbrk(only, "89c");  // these fly over hills
    t_fixed = only && std::strpbrk(only, kFixed);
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
    fake::cfg.read_objects = only && std::strpbrk(only, "defg");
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
        check(spike::cache_save(g_cache_dir + spike::cache_file_name(la, lo, key), key, la, lo, t.lamps, t.ground, t.road_km, {}, ridge ? ridges().get() : nullptr), "the town is saved");
    }

    auto now = [] { return plat::test_now_us() / 1e6; };
    auto settle = [] {  // fixed clock: until the workers have done all of it
        for (int i = 0;; ++i) {
            if (flush_jobs()) { std::lock_guard<std::mutex> lk(g_mx); if (g_jobs.empty() && g_jobs_running == 0) return; }
            if (i < 200) std::this_thread::yield(); else std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    };
    double next = now();
    auto frame = [&](double length) {  // one frame in real time: the workers have as long as in the sim
        const double t = now();
        fake::frame();
        if (t_fixed) { settle(); t_clock_us = t_clock_us + length * 1e6; return 0.0; }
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

    // The guard: the limits are a quarter above what it takes now (in brackets), so a change that brings lights, copies, files
    // or work back fails here.
    if (only && std::strpbrk(only, "defg")) {
        double x = 0, high = 2500, side = 0;
        size_t w0 = 0, p0 = 0, c0 = 0, n0 = 0, news = 0, news_max = 0;
        double ms = 0;
        int frames = 0;
        auto calls = [] { return fake::calls.load + fake::calls.unload + fake::calls.create + fake::calls.destroy; };
        auto start = [&] { w0 = g_writes_done; p0 = fake::placements; c0 = calls(); news = news_max = 0; ms = 0; frames = 0; };
        auto fly = [&](double seconds, double speed) {
            for (int i = 0; i < (int)(seconds / kFrame); ++i, ++frames) {
                x += speed * kFrame;
                fake::set("sim/flightmodel/position/local_x", x);
                cam(x, high, side);
                n0 = t_news;
                const double t = now(), r0 = fake::read_ms;
                frame(0);
                ms += (now() - t) * 1000 - (fake::read_ms - r0);
                news += t_news - n0; news_max = std::max(news_max, t_news - n0);
                if (t_fixed) t_clock_us = t_clock_us + kFrame * 1e6;
                else std::this_thread::sleep_for(std::chrono::duration<double>(std::max(0.0, kFrame - (now() - t))));
            }
        };
        auto say = [&](const char* what, double seconds) {
            std::printf("%-22s files/s %.1f | object calls/s %.1f | places a frame %.1f | memory taken %.1f times a frame, at most %zu | %.2f ms a frame\n", what,
                        (g_writes_done - w0) / seconds, (calls() - c0) / seconds, (double)(fake::placements - p0) / frames, (double)news / frames, news_max, ms / frames);
        };
        fake::set("sim/flightmodel/position/local_y", 2500); fake::set("sim/flightmodel/position/y_agl", 2500);
        fake::set("sim/graphics/view/view_pitch", -8); fake::set("sim/graphics/view/field_of_view_deg", fov = 74);
        auto rest = [&] {  // until there is nothing left to do for 3 s
            size_t seen = calls();
            for (double quiet = now(), t1 = now(); now() - quiet < 3 && now() - t1 < 30;) {
                fly(kFrame, 0);
                if (calls() != seen || !stream_idle()) { seen = calls(); quiet = now(); }
            }
        };
        rest();
        const Drawn d = drawn_now(x, 2500, 0, -8, fov);
        std::printf("drawn: %zu lights on screen, %zu in all, %zu hidden copies, %zu instances, %zu animation blocks\n", d.seen, d.shown, d.copies, d.pieces, d.blocks);
        check(d.seen < 82000 && d.shown < 460000, "lights on screen, and in all (66,000, 368,000)");
        check(d.copies < 500, "hidden copies of lamps (0)");
        check(d.pieces < 1015 && d.blocks < 4100, "instances and animation blocks (812, 3,260)");
        constexpr double kOut = 1500;  // beside the aircraft: an outside view
        // How much of the far light shown is made for the camera's own place.
        auto own_light = [] { size_t own = 0, all = 0; for (int ci : g_live) { const Cell& c = g_cells[ci]; if (!is_far(c.cur)) continue; all += c.held_n; own += c.cur == kLeanBand ? c.held_n : 0; } return 100.0 * own / std::max<size_t>(1, all); };
        const bool swings = std::strchr(only, 'e'), town_ahead = std::strchr(only, 'f'), away = std::strchr(only, 'g');
        if (town_ahead || away) {
        } else if (!swings) {
        fly(kKeepS + 1, 0);  // objects nobody needs any more are kept for kKeepS, then unloaded once
        start(); fly(5, 0); say("camera still", 5);
        check(g_writes_done == w0 && calls() == c0 && fake::placements == p0, "camera still: no file, no object, nothing moved");
        check(news < 4 * (size_t)frames, "camera still: no memory taken (0; a log line or a look at the ground now and then)");
        // An outside view that swings: it went back to every lamp, 288,000 lights became 480,000 and the city looked different
        // (user's flight, 2026-12-23). Once at 1,200 m/s to the side and back, once slower.
        } else for (const double most : {1200.0, 500.0}) {
            size_t peak = 0, held = 0;
            const double w = 0.5, reach = most / w;
            // The first swing takes the city to the outside view, once. After it the lights are fixed.
            if (most > 1000) {
                for (double t = 0; t < 3.1416 / w; t += kFrame) { side = kOut + reach * std::sin(t * w); fly(kFrame, 0); }
                side = kOut;
                rest();
            }
            const size_t f0 = g_writes_done, l0 = fake::calls.load, i0 = fake::calls.create, held0 = held_lights();
            size_t least = held0;
            for (double t = 0; t < 3.1416 / w; t += kFrame) {
                side = kOut + reach * std::sin(t * w);
                fly(kFrame, 0);
                if (((int)(t / kFrame) & 15) == 0) { peak = std::max(peak, drawn_now(x, high, side, -8, fov).seen); held = std::max(held, held_lights()); least = std::min(least, held_lights()); }
            }
            side = kOut;
            const size_t files = g_writes_done - f0, loads = fake::calls.load - l0, made = fake::calls.create - i0;
            rest();
            const size_t after = drawn_now(x, high, side, -8, fov).seen;
            std::printf("camera swings at %.0f m/s: at most %zu lights on screen, %zu to %zu held, %zu files written, %zu loaded, %zu objects made; %zu when it is still again\n", most, peak, least, held, files, loads, made, after);
            check(files == 0 && loads < 40 && made < 40, "a swinging camera: the lights are fixed, nothing is written or loaded again (0)");
            check(held < held0 * 1.01 && least > held0 * 0.99, "a swinging camera: the same lights are held");
            const size_t peak_max = most > 1000 ? 115000 : 91000, held_max = 640000;
            if (peak >= peak_max || held >= held_max || files || loads >= 40 || made >= 40)
                std::printf("limits at %.0f m/s: on screen %zu, must be under %zu: %s | held %zu, must be under %zu: %s | files %zu, must be 0 | loaded %zu and made %zu, must be under 40 | a spot is %.4f mrad for a window %d wide\n", most,
                            peak, peak_max, peak < peak_max ? "fine" : "TOO MANY", held, held_max, held < held_max ? "fine" : "TOO MANY", files, loads, made, g_spot * 1000, dr_win_w ? XPLMGetDatai(dr_win_w) : 0);
            check(peak < peak_max && held < held_max, "a swinging camera: hardly more lights on screen than one at rest, and in all (92,000 and 73,000; 510,000)");
        }
        if (swings) {  // back into the cockpit, and out again
            // Low, where the city is seen flat and what is too much piles up to a band.
            high = 400;
            fake::set("sim/flightmodel/position/local_y", high); fake::set("sim/flightmodel/position/y_agl", high);
            rest();
            const double out0 = own_light();
            const size_t held_out = drawn_now(x, high, 0, -2, fov).seen;
            side = 0; fly(8, 0);
            const double in = own_light();
            rest();
            const size_t held_in = drawn_now(x, high, 0, -2, fov).seen;
            size_t foreign = 0;
            for (int ci : g_live) { const Cell& c = g_cells[ci]; foreign += c.cur == kLeanBand && c.lean->now.places > 0; }
            auto again = [] { return g_why[0] + g_why[1] + g_why[2] + g_why[3]; };  // (files of the finest pieces near the camera do not count)
            const size_t f0 = again();
            side = kOut; fly(4, 0);
            std::printf("light made for the camera's place: outside %.0f %%, 8 s after going back to the cockpit %.0f %%, outside again %.0f %% (%zu far files written again); lights in the cockpit's view: %zu before, %zu then\n", out0, in, own_light(), again() - f0, held_out, held_in);
            check(out0 < 1 && in > 25, "the cockpit does not keep the lights of the outside view (a white band at the horizon)");
            check(foreign == 0 && held_in < held_out, "in the cockpit only the lights seen from there, not the streets seen from high above");
            check(own_light() < 5 && again() - f0 < 20, "out again: the fixed lights are still there");
        }
        if (away) {  // 30 km away from the aircraft and back: the fixed lights stay where they are (4,879 pieces instead of 1,602 in a user's flight)
            for (const bool again : {false, true}) {  // the first time the city goes to the outside view, and the pieces out there get the glow for close by as well
            rest();
            const size_t f0 = g_writes_done, n = g_live.size();
            size_t most = 0;
            for (double t = 0; t < 3.1416 / 0.25; t += kFrame) { side = kOut + 30000 * std::sin(t * 0.25); fly(kFrame, 0); most = std::max(most, g_live.size()); }
            side = kOut;
            std::printf("camera goes 30 km away and back: %zu files written, %zu pieces at rest, at most %zu\n", g_writes_done - f0, n, most);
            if (again) check(g_writes_done - f0 < 5 && most < n * 1.1, "a camera far away and back: nothing is written the second time (0), no second set of pieces");
            }
        }
        if (!swings && !town_ahead && !away) {
        fly(8, 130);
        size_t why0[5];
        std::copy(g_why, g_why + 5, why0);
        const size_t up0 = fake::calls.create;
        start(); fly(12, 130); say("steady flight", 12);
        check(g_writes_done - w0 < 85 * 12, "steady flight over a dense town: files a second (68)");
        check(calls() - c0 < 310 * 12 && fake::placements - p0 < 52 * (size_t)frames, "steady flight: object calls a second, instances moved a frame (245, 41)");
        std::printf("    lamps missing %zu, strength %zu, too many %zu, glow %zu; pieces taking over %zu; created %zu\n", g_why[0] - why0[0], g_why[1] - why0[1], g_why[2] - why0[2], g_why[3] - why0[3], g_why[4] - why0[4], fake::calls.create - up0);
        }
        if (town_ahead) {
        // Low and towards the town: far pieces need more and more of their lamps.
        x = -27000; high = 600;
        fake::set("sim/flightmodel/position/local_y", high); fake::set("sim/flightmodel/position/y_agl", high);
        fake::set("sim/graphics/view/view_heading", 90); fake::set("sim/graphics/view/view_pitch", -3);
        fly(2, 0); rest();
        for (int i = 0; i < 4; ++i) {
            const Shine s = shine_now();
            std::printf("towards the town, %2d s: light of %d far pieces in view %.2f times what it should be, from %.2f to %.2f; %d off by over a quarter\n", i * 7, s.pieces, s.all, s.low, s.high, s.off);
            check(s.pieces > 60 && std::fabs(s.all - 1) < 0.06 && s.off <= 3, "in flight, every far piece shows the light it should");
            if (i < 3) fly(7, 130);
        }
        }
    }

    // Where the camera is, seconds into each part. The aircraft stays at 7,650 m above the middle.
    struct Pose { double x, y, z, fov; };
    struct Part { const char* name; double s; int fast; Pose (*at)(double); double craft = 7650, speed = 0, climb = 0; };  // craft: height of the aircraft; it flies east
    static const auto orbit = [](double t, double r, double y, double speed, double f) { const double w = t * speed / r; return Pose{r * std::sin(w), y, r * std::cos(w), f}; };
    const Part all[] = {
        {"cruise, 250 m/s", 3, 0, [](double) { return Pose{0, 7650, 0, 83}; }, 7650, 250},
        {"outside view swings, 3 km/s", 6, 0, [](double t) { return orbit(t, 6000, 7650, 3000, 83); }},
        {"outside view swings, 9 km/s", 6, 1, [](double t) { return orbit(t, 9000, 8200, 9000, 83); }},
        {"up and down, 4 to 13 km", 6, 1, [](double t) { return Pose{3000, 8500 - 4500 * std::cos(t * 1.8), 3000, 83}; }},
        {"low, 1,500 m, 2 km/s", 6, 1, [](double t) { return orbit(t, 7000, 1530, 2000, 73); }, 40},
        {"zoom, 45 to 100 degrees", 6, 1, [](double t) { return Pose{0, 7650, 9000, 72.5 + 27.5 * std::sin(t * 2.1)}; }},
        {"up and down, 0.8 to 5.8 km", 8, 1, [](double t) { Pose p = orbit(t, 3000, 3300 - 2500 * std::cos(t * 2.4), 1500, 100); return p; }, 40},
        {"standing still after it", 12, 0, [](double) { return Pose{0, 3300, 3000, 100}; }, 40},
        {"hills, swings up and down", 14, 1, [](double t) { return orbit(t, 1500, 700 - 660 * std::cos(t * 1.3), 400, 80); }, 40},
        {"hills, take-off", 14, 0, [](double) { return Pose{0, 0, 0, 74}; }, 45, 80, 12},
        {"X-Plane loads scenery", 10, 1, [](double t) { return orbit(t, 6000, 7650, 2500, 83); }},  // for the first 6 s, and every new instance holds it for 60 ms
        {"the same, without notice", 10, 1, [](double t) { return orbit(t, 9000, 8000, 5000, 83); }},
        {"hills, parked, then away", 14, 1, [](double t) { const double s = std::max(0.0, t - 9); return Pose{2000 * s, 45 + 150 * s, 0, 74}; }, 45},
    };
    std::vector<Part> parts;
    if (only) { for (const char* k = only; *k; ++k) if (const int i = *k >= 'a' ? *k - 'a' + 10 : *k - '0'; !std::strchr("defg", *k) && i >= 0 && i < (int)std::size(all)) parts.push_back(all[i]); }  // (a: the 11th)
    else parts.assign(std::begin(all), std::end(all));
    std::printf("lights off their real place: most, in metres and in pixels one frame later, share over 0.5 px (average / worst frame); glow wrong by 1.2 x, 1.35 x, 1.7 x: share of lights (average / worst frame);\njump: worst frame at 1.35 x in the first %.1f s, not in the others\n", kSettle);
    std::printf("%-28s | %7s %6s %11s | %11s %11s %11s %5s | %6s %6s %8s %7s | %s\n", "part", "metres", "px", "late", "1.2 x", "1.35 x", "1.7 x", "jump", "ms avg", "ms max", "places/f", "files/s", "lights");
    std::vector<size_t> film_from;
    for (const Part& p : parts) {
        const int n = (int)(p.s / kFrame), n0 = (int)(kSettle / kFrame);
        double gone = 0, gone_max = 0, away = 0, lean = 0, stray = 0, behind = 0, calm = 0, last = 0, last_behind = 0, off = 0, off_m = 0, late = 0, late_max = 0, wrong[3] = {}, wrong_max[3] = {}, ms = 0, ms_max = 0, lights = 0, jump = 0;
        size_t rest0 = 0, cut_most = 0, cut_end = 0, why0[5], asks[5] = {};
        const size_t l0 = g_loads_done;
        std::copy(g_why, g_why + 5, why0);
        film_from.push_back(film::frames.size());
        const size_t w0 = g_writes_done, p0 = fake::placements;
        const bool loading = p.name == all[10].name || p.name == all[11].name;
        const uint32_t stalls0 = g_hold.stalls;
        // A take-off starts on the runway. The first part would else begin with a fall from 7,650 m in one frame, which is a new
        // flight in X-Plane, with everything loaded before it is shown.
        for (int i = &p == &parts[0] && p.climb ? -(int)(5 / kFrame) : 0; i < 0; ++i) {
            fake::set("sim/flightmodel/position/local_y", p.craft);
            fake::set("sim/flightmodel/position/y_agl", p.craft);
            fake::set("sim/graphics/view/field_of_view_deg", p.at(0).fov);
            cam(p.at(0).x, p.at(0).y + p.craft, p.at(0).z);
            frame(kFrame);
        }
        for (int i = 0; i < n; ++i) {
            if (i == n - (int)kFps) rest0 = g_writes_done;
            const bool busy = loading && i * kFrame < 6;
            fake::cfg.create_blocks_ms = busy ? 60 : 0;
            fake::set("sim/graphics/scenery/async_scenery_load_in_progress", busy && p.name == all[10].name);
            const Pose v = p.at(i * kFrame);
            const double x = p.speed * i * kFrame, up = p.climb * i * kFrame;
            fake::set("sim/flightmodel/position/local_x", x);
            fake::set("sim/flightmodel/position/local_y", p.craft + up);
            fake::set("sim/flightmodel/position/y_agl", p.craft + up);
            cam(v.x + x, v.y + up + (p.climb ? p.craft : 0), v.z);
            fake::set("sim/graphics/view/field_of_view_deg", v.fov);
            const double m = frame(kFrame);
            film::shoot();
            if (ridge) {
                size_t l1, a1;
                unseen_late(l1, a1);
                const double pc = 100.0 * l1 / std::max<size_t>(1, a1);
                gone += pc / n; gone_max = std::max(gone_max, pc);
                size_t b = 0;
                for (int ci : g_live) b += g_cells[ci].held_n;
                away += 100.0 * (1 - (double)b / std::max<size_t>(1, b + hidden_by_hills())) / n;
            }
            for (const LoadReq& q : g_load_reqs) { const Cell& k = g_cells[q.cell]; ++asks[k.hole && g_frame - k.hole <= 8 ? 0 : (k.wait_last && g_frame - k.wait_last <= 8) || (k.soon && g_frame - k.soon <= 8) ? 1 : q.seen ? 2 : k.cur >= 0 ? 3 : 4]; }
            ms += m; ms_max = std::max(ms_max, m);
            const Pose then = p.at((i + 1) * kFrame);
            const Look l = look(v.fov, {then.x + p.speed * (i + 1) * kFrame, then.y + p.climb * (i + 1) * kFrame + (p.climb ? p.craft : 0), then.z});
            off = std::max(off, l.off_px);
            cut_most = std::max(cut_most, l.cut); cut_end = l.cut;
            off_m = std::max(off_m, l.off_m);
            if (i < n0) { jump = std::max(jump, 100.0 * l.wrong[1] / std::max<size_t>(1, l.lights)); continue; }
            const double pct = 100.0 / std::max<size_t>(1, l.lights), la = pct * l.late;
            if (pct * l.stray > 2) last = i * kFrame;
            if (pct * l.stray_behind > 2) last_behind = i * kFrame;
            lean += pct * l.lean / (n - n0); stray = std::max(stray, pct * l.stray);
            if (i >= 2 * n0) { behind = std::max(behind, pct * l.stray_behind); calm = std::max(calm, pct * l.stray); }  // twice as long after the jump
            late += la / (n - n0); late_max = std::max(late_max, la);
            for (int k = 0; k < 3; ++k) { wrong[k] += pct * l.wrong[k] / (n - n0); wrong_max[k] = std::max(wrong_max[k], pct * l.wrong[k]); }
            lights += (double)l.lights / (n - n0);
        }
        std::printf("%-28s | %7.1f %6.2f %5.1f/%5.1f | %5.1f/%5.1f %5.1f/%5.1f %5.1f/%5.1f %5.1f | %6.2f %6.2f %8.0f %7.0f | %.0f\n", p.name, off_m, off, late, late_max, wrong[0], wrong_max[0], wrong[1], wrong_max[1], wrong[2], wrong_max[2], jump, ms / n, ms_max, (double)(fake::placements - p0) / n, (g_writes_done - w0) / p.s, lights);

        std::printf("    written again: lamps missing %zu, strength %zu, too many %zu, glow %zu; pieces taking over %zu\n", g_why[0] - why0[0], g_why[1] - why0[1], g_why[2] - why0[2], g_why[3] - why0[3], g_why[4] - why0[4]);
        std::printf("    loads a frame %.1f; waiting to load, average: nothing shown %zu, takes over %zu, seen %zu, other band %zu, ahead %zu\n", (double)(g_loads_done - l0) / n, asks[0] / n, asks[1] / n, asks[2] / n, asks[3] / n, asks[4] / n);
        if (loading) {
            std::printf("    X-Plane loading scenery froze %u times\n", g_hold.stalls - stalls0);
            check(g_hold.stalls - stalls0 <= 2, "X-Plane is left alone while it loads scenery");
        }
        if (ridge) {
            std::printf("    behind hills and not shown: %.0f %% of the lights; in sight but not shown: %.2f %%, at most %.1f %% in a frame\n", away, gone, gone_max);
            check(gone < 0.1 && gone_max < 1.5, "lights are back before they come into sight");
            check(p.fast || away > 15, "lights behind hills are not shown");
            if (p.name == all[12].name) {
                std::printf("    lamps behind the ground left out of %zu pieces while parked, of %zu at the end\n", cut_most, cut_end);
                check(cut_most > 20, "a parked aircraft: hidden lamps are left out, one by one");
                check(cut_end == 0, "away from there, every lamp is back");
                std::printf("    from 0 to 2,000 m/s at 9 s: files for the old place until %.1f s in view, %.1f s behind the camera\n", last, last_behind);
                check(last < 10.5 && last_behind < 12, "files for the old place are gone soon after a sudden start");
            }
        }
        std::printf("    lean files hold %.0f %% of the lights; at most %.1f %% from one for another place in view; from 3 s on %.1f %%, and %.1f %% behind the camera\n", lean, stray, calm, behind);
        size_t rest_writes = g_writes_done - rest0;  // in the last second
        int more = 0;
        if (p.name == all[7].name)  // on a busy PC the loading after the swings takes longer: a quiet second must come
            for (; more < 10 && rest_writes >= 5; ++more) { rest0 = g_writes_done; for (int i = 0; i < (int)kFps; ++i) frame(kFrame); rest_writes = g_writes_done - rest0; }
        if (&p == &parts.back()) std::printf("files written in the last second at rest: %zu (after %.0f s)\n", rest_writes, p.s + more);
        std::fflush(stdout);
        if (!real) {
            if (p.name == all[7].name) check(rest_writes < 5, "a camera at rest: no file is written again");
            check(off_m < 0.01 && off < 0.01, "every light stays at its real place, whatever the camera does");
            const bool easy = !p.fast;  // the camera of a flight, or at rest: nothing to see at all
            if (p.name != all[12].name) check(stray < 12 && (!easy || calm < 2), "a lean file is only shown near the places it is for");
            if (p.name != all[12].name) check(behind < (easy ? 2 : 12), "outside the view too, a little later");
            if (p.name == all[7].name) check(lean == 0, "outside the lights are fixed: no file for where the camera is");
            check(easy ? wrong[1] < 2 && wrong_max[1] < 8 : wrong[1] < 15 && wrong_max[2] < 8, "the glow follows the camera");
        }
    }
    std::printf("\nWhat one sees change, lamp by lamp (1 in 8 looked at):\n%-28s | %9s %9s | %5s %5s %5s | %9s | %6s %6s | %s\n", "part", "change/s", "needed", "pops", "again", "over", "flips/s", "dark", "bright", "lamps");
    for (size_t i = 0; i < parts.size(); ++i) {
        const film::Result r = film::watch(film_from[i], i + 1 < parts.size() ? film_from[i + 1] : film::frames.size(), kFps);
        std::printf("%-28s | %7.1f %% %7.1f %% | %5.1f %5.1f %5.1f | %9.2f | %4.1f %% %4.1f %% | %zu\n", parts[i].name, r.change, r.needed, r.pops, r.again, r.over, r.flips, r.dark, r.bright, r.lamps);
        std::fflush(stdout);
        if (real || ridge || &parts[i] == &parts[0] || parts[i].name == all[1].name || parts[i].name == all[2].name) continue;  // these take the city to the outside view, once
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
