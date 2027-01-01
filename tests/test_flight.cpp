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

#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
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
constexpr const char* kFixed = "ehijks";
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
        const double p = spike::glow_share(k.d, g_ground_mid), on = s.states == kBothStates ? std::max(0.0f, value[3 + i]) : s.states == spike::kGlowFar ? 1 : 0;
        // Seen flat: what is wanted then, and the lamps that are off. (A far file shows an eighth of what it holds at least: kThinLeast.)
        const double lit = s.spare ? s.flat[i] * spike::part_on((int)std::lround(16 * value[7])) : s.thin ? spike::part_on((int)std::lround(-16 * std::min(0.0f, value[3 + i]))) : 1;
        const double all = (spike::glow_near(k.d, k.down) * (1 - p) + spike::glow_far(k.d, k.down, g_ground_mid) * p) * spike::flat_share(k.d, k.down, g_wide);
        *want += s.thin ? std::max(all, (double)kThinLeast * (s.states == kBothStates ? s.near_t[i] : 1)) : all;
        if (c.cur == kLeanBand && !s.states) has += c.lean->now.lit[i] * lit;  // one strength: what it was written for
        else has += (s.near_t[i] * (1 - on) + s.far_t[i] * on) * lit;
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

// The picture as X-Plane shows it, 1920 x 1080, by the strength measured on its dots (docs/07 and 08): what one sees change.
struct Picture { std::vector<float> at; double light = 0; size_t seen = 0, shown = 0, copies = 0, blocks = 0; };
Picture picture_now(double x, double y, double z, double heading, double pitch, double fov) {
    struct Work { sim::Camera cam; Picture p; } w;
    w.cam.x = x; w.cam.y = -z; w.cam.z = y; w.cam.hdg = heading; w.cam.pitch = pitch; w.cam.fov = fov;
    w.cam.set();
    w.p.at.assign(1920 * 1080, 0);
    std::vector<fake::DrawnInstance> list;
    fake::each_light([](const fake::LightCall& l, void* ref) {
        Work& o = *(Work*)ref;
        if (l.hidden_by) { ++o.p.copies; return; }
        ++o.p.shown;
        double sx, sy, dist;
        if (l.cd <= 1 || !o.cam.project(l.x, -l.z, l.y, sx, sy, dist) || sx < 2 || sy < 2 || sx >= 1918 || sy >= 1078) return;
        ++o.p.seen;
        const double hz = dist / 60000, strong = 0.2 / std::pow(85.0, 0.72) * std::pow(l.cd / (dist * dist * 1e-6), 0.72) * std::exp(-hz * hz);
        const int px = (int)sx, py = (int)sy;
        const double fx = sx - px - 0.5, fy = sy - py - 0.5;
        for (int b = -1; b <= 1; ++b) for (int a = -1; a <= 1; ++a) o.p.at[(size_t)(py + b) * 1920 + px + a] += (float)(strong * std::exp(-((b - fy) * (b - fy) / 0.95 + (a - fx) * (a - fx) / 1.25)));
    }, &w, &list);
    for (const auto& i : list) w.p.blocks += i.blocks;
    for (float& v : w.p.at) { v = 255 * std::pow(1 - std::exp(-v - 0.0012f), 1 / 2.2f); w.p.light += v; }
    w.p.light /= w.p.at.size();
    return w.p;
}
// Of two pictures: how much light changed, as a share of all of it (%), and how many squares of 24 x 24 pixels changed by more than 6 of 255 levels.
struct Change { double light = 0; int squares = 0; };
Change between(const Picture& a, const Picture& b) {
    Change c;
    double sum = 0, all = 0;
    const float dark = 255 * std::pow(1 - std::exp(-0.0012f), 1 / 2.2f);
    for (int by = 0; by < 45; ++by) for (int bx = 0; bx < 80; ++bx) {
        double one = 0;
        for (int y = by * 24; y < by * 24 + 24; ++y) for (int x = bx * 24; x < bx * 24 + 24; ++x) {
            const size_t i = (size_t)y * 1920 + x;
            one += a.at[i] - b.at[i]; all += b.at[i] - dark;
        }
        sum += std::fabs(one);
        c.squares += std::fabs(one) / 576 > 6;
    }
    c.light = 100 * sum / std::max(all, 1.0);
    return c;
}

// The same picture a while later: only what was taken away or put there since. How the lights of a piece follow the height they are
// seen from is no part of it: pieces that stayed have those values as they were, new ones as they would be for a camera at `eye`.
struct Kept {
    std::map<size_t, std::array<float, 8>> was;
    Vec3 eye;
    static void each(const std::function<void(XPLMInstanceRef, const Cell&, const FarShown*)>& f) {
        for (int ci : g_live) { Cell& c = g_cells[ci]; if (c.inst) f(c.inst, c, is_far(c.cur) ? &far_shown(c) : nullptr); }
        for (const Dissolve& d : g_dissolves) for (const Ghost& g : d.out) f(g.inst, g_cells[g.cell], g_cells[g.cell].gen == g.gen ? &g.far_now : nullptr);
    }
    void take() {
        was.clear(); eye = g_cam_ecef;
        each([&](XPLMInstanceRef r, const Cell&, const FarShown*) { size_t id; const float* v = fake::values(r, id); std::copy(v, v + 8, was[id].begin()); });
    }
    Picture again(const std::function<Picture()>& shot) const {
        std::vector<std::pair<float*, std::array<float, 8>>> put_back;
        const Vec3 cam = std::exchange(g_cam_ecef, eye);
        each([&](XPLMInstanceRef r, const Cell& c, const FarShown* s) {
            size_t id;
            float* v = fake::values(r, id);
            std::array<float, 8> now; std::copy(v, v + 8, now.begin());
            put_back.push_back({v, now});
            if (const auto it = was.find(id); it != was.end()) std::copy(it->second.begin() + 3, it->second.end(), v + 3);
            else if (s && follows(*s)) { FarShown t = *s; glow_shares(c, t); for (int i = 0; i < 4; ++i) v[3 + i] = t.share[i]; v[7] = t.spare ? 1 - t.part : now[7]; }
        });
        g_cam_ecef = cam;
        const Picture p = shot();
        for (const auto& [v, now] : put_back) std::copy(now.begin(), now.end(), v);
        return p;
    }
};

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
    for (size_t i = 0; i < g_cells.size(); ++i) { const Cell& c = g_cells[(int)i]; if (c.alive && !c.dying && c.hill == kBehind && c.cur < 0 && c.want >= 0 && stamp_of(c) > g_walk_t - 1e6) n += c.lights[c.want]; }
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
// What X-Plane's far limit leaves out: an object that lies as a whole more than `limit` straight ahead of the camera.
struct Limit { size_t pieces = 0, lights = 0, cut = 0; };
Limit beyond_limit(double x, double y, double z, double heading, double limit) {
    struct Box { double lo[3] = {1e18, 1e18, 1e18}, hi[3] = {-1e18, -1e18, -1e18}; size_t shown = 0; };
    std::map<const void*, Box> all;
    fake::each_light([](const fake::LightCall& l, void* ref) {
        Box& b = (*(std::map<const void*, Box>*)ref)[l.inst];
        const double p[3] = {l.x, l.y, l.z};
        for (int k = 0; k < 3; ++k) { b.lo[k] = std::min(b.lo[k], p[k]); b.hi[k] = std::max(b.hi[k], p[k]); }
        b.shown += !l.hidden_by && l.cd > 1;
    }, &all);
    const double fx = std::sin(heading * geo::kDeg), fz = -std::cos(heading * geo::kDeg);
    Limit r;
    for (const auto& [inst, b] : all) {
        if (!b.shown) continue;
        const double half = 0.5 * std::sqrt((b.hi[0] - b.lo[0]) * (b.hi[0] - b.lo[0]) + (b.hi[1] - b.lo[1]) * (b.hi[1] - b.lo[1]) + (b.hi[2] - b.lo[2]) * (b.hi[2] - b.lo[2]));
        ++r.pieces; r.lights += b.shown;
        r.cut += (0.5 * (b.lo[0] + b.hi[0]) - x) * fx + (0.5 * (b.lo[2] + b.hi[2]) - z) * fz - half > limit;
    }
    (void)y;
    return r;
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
        Cell& c = g_cells[ci];
        catch_up(c);
        if (!c.inst || !is_far(c.cur) || c.hidden || c.fade_step != 255 || c.ghosts || c.lights[c.cur] < 40 || !in_view(c, 0)) continue;
        spike::FarView v = full_view(c);
        v.states = spike::glow_states(c.near_m, c.near_m + 2 * c.radius, g_ground_mid);
        v.flat = 1; v.flat_at = {(float)v.x, (float)v.y, (float)v.z};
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
    fake::cfg.read_objects = only && std::strpbrk(only, "defghijrs");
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
    // Light files of the last flight, and of one whose files were not all deleted: gone once the workers have time for it.
    for (const char* d : {"generated/t+50+008_1", "generated/t+50+009_2", "generated_old1/t+51+008_3"}) {
        fs::create_directories(plug / d);
        for (int i = 0; i < 40; ++i) std::ofstream(plug / d / ("q8_" + std::to_string(i) + "_2.obj")) << "I\n";
    }
    std::ofstream(plug / "generated/q8_1_1_2.obj") << "I\n";
    std::ofstream(plug / "generated/notes.txt") << "mine";
    fs::create_directories(plug / "generated_old_pictures"); std::ofstream(plug / "generated_old_pictures/one.txt") << "mine";
    if (const char* from = std::getenv("LG_CACHE")) for (const auto& e : fs::directory_iterator(from)) fs::copy_file(e.path(), plug / "cache" / e.path().filename());
    char a[256], b[256], c[256];
    check(XPluginStart(a, b, c) == 1, "plugin starts");
    lg::stream_no_invite();
    XPluginEnable();
    check(!fs::exists(plug / "generated/t+50+008_1") && !fs::exists(plug / "generated/q8_1_1_2.obj"), "old light files are out of the way at once");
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

    if (only && std::strchr(only, 'k')) {
        // Sunrise, a flight over new pieces in daylight, then dusk at the new position.
        fake::set("sim/graphics/scenery/sun_pitch_degrees", 30);
        fake::set("sim/graphics/scenery/percent_lights_on", 0);
        for (int i = 0; i < 240; ++i) frame(kFrame);
        check(g_day_off && held_lights() == 0, "sunrise takes down the lights");
        const size_t writes = g_writes_done, loads = fake::calls.load;
        for (int i = 1; i <= 240; ++i) {
            const double x = i * 250 * kFrame;
            fake::set("sim/flightmodel/position/local_x", x);
            cam(x, ph, 0);
            frame(kFrame);
        }
        std::printf("daylight: %zu writes, %zu loads\n", g_writes_done - writes, fake::calls.load - loads);
        check(g_writes_done == writes && fake::calls.load == loads, "no new lamp files or object loads in daylight");
        fake::set("sim/graphics/scenery/sun_pitch_degrees", kDuskStartDeg + 1);
        for (int i = 0; i < 240; ++i) frame(kFrame);
        check(!g_day_off && held_lights() > 1000 && fake::calls.load > loads, "lamps load again before sunset");
    }

    // The guard: the limits are a quarter above what it takes now (in brackets), so a change that brings lights, copies, files
    // or work back fails here.
    if (only && std::strpbrk(only, "defgh")) {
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
        const bool swings = std::strchr(only, 'e'), town_ahead = std::strchr(only, 'f'), away = std::strchr(only, 'g'), apart = std::strchr(only, 'h');
        if (town_ahead || away || apart) {
        } else if (!swings) {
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
        if (apart) {  // over 50 km away from the aircraft: until 2.0 that was taken for a camera in the parked aircraft, and the city went dark beyond it
            fake::set("sim/flightmodel/position/local_y", 60); fake::set("sim/flightmodel/position/y_agl", 3);
            high = 60; side = 0;
            rest();
            size_t held[2] = {}, lean[2] = {};
            double off[2] = {};
            for (int i = 0; i < 2; ++i) {
                high = 11000; side = i ? 51500 : 47000;  // 52.6 and 48.2 km away
                rest();
                held[i] = held_lights();
                for (int ci : g_live) lean[i] += g_cells[ci].cur == kLeanBand;
                off[i] = std::hypot(g_cz - side, g_cy - high);
            }
            std::printf("camera 48 and 53 km from the aircraft: %zu and %zu lights held, %zu and %zu lean files, taken to be %.0f and %.0f m from where it is\n", held[0], held[1], lean[0], lean[1], off[0], off[1]);
            check(held[0] > 1000 && held[1] > held[0] * 0.85 && held[1] < held[0] * 1.15, "50 km from the aircraft nothing changes: the same lights");
            check(lean[0] == 0 && lean[1] == 0 && off[0] < 1 && off[1] < 1, "a camera far from the aircraft counts where it is");
            // Right after a load X-Plane's camera can be on the other side of the world: that one does not count.
            const double t = 1e15, was = g_pre_t;
            g_pre_t = t;
            check(!camera_trusted(6e6, t + 1e6) && !camera_trusted(60000, t + 1e6), "just loaded: a camera far away does not count yet");
            check(camera_trusted(10, t + 2e6) && camera_trusted(60000, t + 3e6) && !camera_trusted(6e6, t + 3e6), "once it has been at the aircraft it counts, but not from another continent");
            g_pre_t = t + 20e6;
            check(!camera_trusted(60000, t + 21e6) && camera_trusted(60000, t + 31e6), "or after 10 s");
            g_pre_t = was;
        }
        if (!swings && !town_ahead && !away && !apart) {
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

    if (only && std::strchr(only, 'r')) {
        // The slider of the replay: the aircraft jumps along its approach, the camera with it (user's video, 2026-12-29: after every
        // jump whole blocks of lights towards the horizon got brighter and dimmer for seconds).
        fake::set("sim/graphics/view/visibility_effective_m", 15234);
        fake::set("sim/graphics/view/field_of_view_deg", fov = 110);
        const double heading = 110, pitch = -14, from = real ? 1850 : -7000;
        fake::set("sim/graphics/view/view_heading", heading); fake::set("sim/graphics/view/view_pitch", pitch);
        double cx = 0, cy = 0, cz = 0;
        auto put = [&](double along) {
            const double x = from + along, up = 15 + std::max(0.0, along) * 0.0524, y = up + 35;
            fake::set("sim/flightmodel/position/local_x", x); fake::set("sim/flightmodel/position/local_y", y); fake::set("sim/flightmodel/position/local_z", -600);
            fake::set("sim/flightmodel/position/y_agl", up);
            cx = x - 50; cy = y + 25; cz = -580;
            cam(cx, cy, cz);
        };
        auto rest = [&] { const double t1 = now(); for (int quiet = 0; quiet < 12 && now() - t1 < 40;) { frame(kFrame); quiet = stream_idle() ? quiet + 1 : 0; } };
        put(7000);
        rest();
        for (int i = 0; i < 30; ++i) frame(kFrame);
        const size_t held0 = held_lights();
        const Picture p0 = picture_now(cx, cy, cz, heading, pitch, fov);
        std::printf("at rest: %zu lights held, %zu shown, %zu on screen, %zu animation blocks, mean light %.2f\n", held0, p0.shown, p0.seen, p0.blocks, p0.light);
        struct Jump { const char* what; std::vector<double> way; };
        std::vector<Jump> jumps = {{"400 m", {6600}}, {"1 km", {5600}}, {"2.6 km", {3000}}, {"over the runway", {1000, -350, -650, 650, 4000}}, {"4 km", {8000}}, {"300 m", {7700}}, {"2 km back", {5700}}};
        if (real) jumps = {{"1 km", {6000}}, {"2.6 km", {3400}}, {"4 km", {7400}}, {"2 km back", {5400}}};
        Jump drag{"dragged 1.8 km", {}};  // slowly: 50 m in every frame
        for (int i = 1; i <= 36; ++i) drag.way.push_back(jumps.back().way.back() + i * 50);
        jumps.push_back(drag);
        if (const char* n = std::getenv("LG_JUMPS")) jumps.resize(std::min<size_t>(jumps.size(), std::atoi(n)));
        std::printf("%-16s | light that is not yet as it stays (%%), and squares that still change, after so many frames\n", "jump");
        double late_light = 0, held_most = 0;
        int late_squares = 0;
        size_t made = 0;
        for (const Jump& j : jumps) {
            const size_t w0 = g_writes_done, l0 = fake::calls.load, i0 = fake::calls.create;
            std::vector<std::pair<int, Picture>> seen;
            size_t most = 0;
            double ms_max = 0;
            for (double at : j.way) { put(at); frame(kFrame); most = std::max(most, held_lights()); }
            for (int i = 1; i <= 60; ++i) {
                if (i > 1) ms_max = std::max(ms_max, frame(kFrame));
                most = std::max(most, held_lights());
                for (int k : {1, 4, 8, 12, 18, 24, 36, 48, 60}) if (i == k) seen.push_back({i, picture_now(cx, cy, cz, heading, pitch, fov)});
            }
            std::printf("%-16s |", j.what);
            for (const auto& [i, p] : seen) { const Change c = between(p, seen.back().second); std::printf(" %d: %.1f/%d", i, c.light, c.squares); }
            std::printf(" | mean light %.2f, then %.2f | %zu files, %zu loads, %zu made, at most %zu held, %zu at the end, %zu on screen, %.1f ms\n", seen[0].second.light, seen.back().second.light, g_writes_done - w0, fake::calls.load - l0,
                        fake::calls.create - i0, most, held_lights(), seen.back().second.seen, ms_max);
            for (const auto& [i, p] : seen) if (i == 18 || i == 24 || i == 36) { late_light += between(p, seen.back().second).light; late_squares += between(p, seen.back().second).squares; }
            held_most = std::max(held_most, (double)most / held_lights()); made += fake::calls.create - i0;
            std::fflush(stdout);
        }
        const double light = late_light / (3 * jumps.size()), squares = (double)late_squares / (3 * jumps.size());
        std::printf("1.5 to 3 s after a jump: %.2f %% of the light, %.1f squares not as they stay; at most %.2f x the lights held afterwards; %zu instances made\n", light, squares, held_most, made);
        check(light < 4 && squares < 50, "the lights are as they stay soon after a jump of the aircraft (1.9 %, 23 squares; before it 10 %, 125)");
        check(held_most < 1.55, "lights held meanwhile (1.40 times what is held afterwards; before it 1.66 to 1.74)");
    }

    if (only && std::strchr(only, 's')) {
        // Flown and looked around as a user does: how much of the picture the plugin itself changes. Every half second the lights as they
        // were are compared with those of half a second later, both seen from where the camera was then.
        fake::set("sim/graphics/view/visibility_effective_m", 40000);
        struct At { double x, up, z, cx, cy, cz, heading, pitch; };  // aircraft, camera from there
        struct Way { const char* what; double s, fov; std::function<At(double)> at; };
        const double x0 = real ? 1850 : -7000;
        const auto back = [](At a, double turn) { const double r = (a.heading + turn) * geo::kDeg; a.cx = -50 * std::sin(r); a.cz = 50 * std::cos(r); a.cy = 14; a.heading += turn; return a; };  // behind the aircraft
        // The outside view, turned with the mouse: for 1.2 s, then 2.4 s of rest, to another side and height every time.
        const auto mouse = [](At a, double t, double r) {
            static const double to[][2] = {{0, 12}, {100, 35}, {-60, 5}, {170, 50}, {40, 15}, {-130, 30}, {0, 3}, {80, 60}};
            const int n = std::max(0, (int)std::floor(t / 3.6));
            const double k = std::clamp((t / 3.6 - n) * 3, 0.0, 1.0), s = k * k * (3 - 2 * k);
            const double turn = to[n % 8][0] * (1 - s) + to[(n + 1) % 8][0] * s, up = to[n % 8][1] * (1 - s) + to[(n + 1) % 8][1] * s;
            const double h = (90 + turn) * geo::kDeg, e = up * geo::kDeg;
            a.cx = -r * std::cos(e) * std::sin(h); a.cz = r * std::cos(e) * std::cos(h); a.cy = r * std::sin(e);
            a.heading = 90 + turn; a.pitch = -up;
            return a;
        };
        const auto landing = [&](double t) { return At{x0 + 1500 + 70 * t, 330 - 3.5 * t, -600, 0, 0, 0, 90, 0}; };
        const std::vector<Way> ways = {
            {"low, straight on", 20, 110, [&](double t) { return back({x0 + 75 * t, 400, -600, 0, 0, 0, 90, -10}, 0); }},
            {"low, looks around", 20, 80, [&](double t) { return At{x0 + 1500 + 75 * t, 400, -600, 0, 1, 0, 90 + 100 * std::sin(t * 0.9), -6}; }},
            {"low, camera round it", 20, 110, [&](double t) { return back({x0 + 3000 + 75 * t, 400, -600, 0, 0, 0, 90, -10}, 18 * t); }},
            {"low, turns", 20, 80, [&](double t) { const double w = 3 * t * geo::kDeg, r = 75 / (3 * geo::kDeg); return At{x0 + 4500 + r * std::sin(w), 400, -600 + r * (1 - std::cos(w)), 0, 1, 0, 90 + 3 * t, -6}; }},
            {"climbs", 20, 80, [&](double t) { return At{x0 + 4500 + 90 * t, 400 + 12 * t, 1200, 0, 1, 0, 90, -4}; }},
            {"comes down", 20, 80, [&](double t) { return At{x0 + 7500 - 75 * t, 700 - 5 * t, 1200, 0, 1, 0, 270, -4}; }},
            {"2,500 m, straight on", 15, 80, [&](double t) { return At{x0 - 3000 + 130 * t, 2500, 1200, 0, 1, 0, 90, -10}; }},
            {"lands, mouse at 100 m", 29, 90, [&](double t) { return mouse(landing(t), t, 100); }},
            {"lands, mouse at 300 m", 29, 90, [&](double t) { return mouse(landing(t), t, 300); }},
            {"the same, was outside", 29, 90, [&](double t) { return mouse(landing(t), t, t < -10 ? 900 : 100); }},
            {"wheel, 150 to 800 m", 29, 90, [&](double t) { return mouse(landing(t), 0, 475 - 325 * std::cos(t * 0.6)); }},
            {"stands, mouse at 100 m", 29, 90, [&](double t) { return mouse({x0, 5, -600, 0, 0, 0, 90, 0}, t, 100); }},
            {"stands, looks around", 15, 80, [&](double t) { return At{x0, 5, -600, 0, 3, 0, 90 + 100 * std::sin(t * 0.9), -2}; }},
        };
        const char* pick = std::getenv("LG_WAYS");
        std::printf("%-22s | changed by the plugin in half a second: light %%, squares, most squares | a second: files, loads, made | held, on screen, blocks, mean light\n", "");
        for (size_t w = 0; w < ways.size(); ++w) {
            if (pick && !std::strchr(pick, (char)('a' + w))) continue;
            const Way& y = ways[w];
            fake::set("sim/graphics/view/field_of_view_deg", fov = y.fov);
            At a{};
            auto put = [&](double t) {
                a = y.at(t);
                fake::set("sim/flightmodel/position/local_x", a.x); fake::set("sim/flightmodel/position/local_y", 30 + a.up); fake::set("sim/flightmodel/position/local_z", a.z);
                fake::set("sim/flightmodel/position/y_agl", a.up);
            };
            auto look = [&](const At& a) {
                fake::set("sim/graphics/view/view_heading", a.heading); fake::set("sim/graphics/view/view_pitch", a.pitch);
                cam(a.x + a.cx, 30 + a.up + a.cy, a.z + a.cz);
            };
            auto shot = [&](const At& a) { look(a); return picture_now(a.x + a.cx, 30 + a.up + a.cy, a.z + a.cz, a.heading, a.pitch, fov); };
            // Flown for a while first: what comes with the start does not count.
            for (double t = -20; t < 0; t += kFrame) { put(std::max(t, -20.0)); look(a); frame(kFrame); }
            const size_t w0 = g_writes_done, l0 = fake::calls.load, i0 = fake::calls.create;
            constexpr int kWindow = 6;
            double light = 0, squares = 0, held = 0, seen = 0, mean = 0, blocks = 0;
            int most = 0, n = 0;
            put(0); look(a); frame(kFrame);
            for (int i = 1; i * kFrame < y.s; ++n) {
                const At from = a;
                const Picture p = shot(from);
                Kept kept;
                kept.take();
                for (int k = 0; k < kWindow; ++k, ++i) { put(i * kFrame); look(a); frame(kFrame); }
                const Change c = between(kept.again([&] { return shot(from); }), p);
                look(a);
                light += c.light; squares += c.squares; most = std::max(most, c.squares); held += held_lights(); seen += p.seen; mean += p.light; blocks += p.blocks;
                if (std::getenv("LG_EACH")) std::printf("  %5.1f s: %.2f %% %d\n", i * kFrame, c.light, c.squares);
            }
            std::printf("%-22s | %.2f %%  %.1f  %d | %.0f  %.0f  %.0f | %.0f  %.0f  %.0f  %.2f\n", y.what, light / n, squares / n, most, (g_writes_done - w0) / y.s, (fake::calls.load - l0) / y.s, (fake::calls.create - i0) / y.s, held / n, seen / n, blocks / n, mean / n);
            std::fflush(stdout);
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
    if (only) { for (const char* k = only; *k; ++k) if (const int i = *k >= 'a' ? *k - 'a' + 10 : *k - '0'; !std::strchr("defghi", *k) && i >= 0 && i < (int)std::size(all)) parts.push_back(all[i]); }  // (a: the 11th)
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
        std::printf("%-28s | %7.1f %% %7.1f %% | %5.1f %5.1f %5.1f | %9.3f | %4.1f %% %4.1f %% | %zu\n", parts[i].name, r.change, r.needed, r.pops, r.again, r.over, r.flips, r.dark, r.bright, r.lamps);
        std::fflush(stdout);
        if (real || ridge || &parts[i] == &parts[0] || parts[i].name == all[1].name || parts[i].name == all[2].name) continue;  // these take the city to the outside view, once
        check(r.dark < 3, "no block goes without its light");
        check(r.flips < 0.05 && r.change < 4, "the city stays as it is while the camera swings");
    }
    check(fake::errors == 0, "no X-Plane call is misused");
    // X-Plane leaves out what lies as a whole beyond its far limit. From high up, looking at the town from far beyond it, and from
    // every direction the camera turns to: every piece of it is drawn (user's video, 2026-12-27: boxes at the horizon).
    struct { double visibility, away; const char* what; } const looks[] = {{100000, 170000, "clear, 170 km away"}, {100000, 215000, "the camera went on for 45 km"}, {25000, 170000, "in haze"}};
    if (only && std::strchr(only, 'i')) for (const auto& look : looks) {
        const double x = -look.away, y = 10668 - x * x / (2 * 6371000.0);  // on a round earth
        fake::set("sim/graphics/view/visibility_effective_m", look.visibility);
        fake::set("sim/flightmodel/position/local_x", x); fake::set("sim/flightmodel/position/local_y", y); fake::set("sim/flightmodel/position/y_agl", 10668);
        cam(x, y + 5, 0);
        const double limit = std::min(100000.0, 2 * look.visibility + 1500);
        const double t1 = now();
        for (int quiet = 0; quiet < 60 && now() - t1 < 40;) { frame(kFrame); quiet = stream_idle() ? quiet + 1 : 0; }
        size_t cut = 0, pieces = 0, lights = 0;
        for (double heading : {90.0, 70.0, 110.0, 45.0, 135.0}) {
            const Limit l = beyond_limit(x, y + 5, 0, heading, limit);
            cut = std::max(cut, l.cut); pieces = l.pieces; lights = l.lights;
        }
        std::printf("far limit, %s: %zu pieces, %zu lights, at most %zu pieces left out by X-Plane\n", look.what, pieces, lights, cut);
        check(pieces >= 4 && lights > 900, "the town is there (4 pieces, 990 to 1,510 lights)");
        check(cut == 0, "X-Plane draws every piece out to the horizon");
    }
    if (only && std::strchr(only, 'i')) {  // an outside view that leaves at 2 km/s: at no moment is one left out
        size_t cut = 0, looked = 0;
        fake::set("sim/graphics/view/visibility_effective_m", 100000);
        for (double away = 120000; away < 230000; away += 2000 * kFrame, ++looked) {
            const double x = -away, y = 10668 - x * x / (2 * 6371000.0);
            cam(x, y, 0);
            frame(kFrame);
            if (away > 135000 && looked % 8 == 0) cut += beyond_limit(x, y, 0, 90, 100000).cut;
        }
        std::printf("far limit, a camera that leaves at 2 km/s: %zu pieces left out, added up over %zu looks\n", cut, looked / 8);
        check(cut == 0, "nor while the camera moves");
    }
    if (only && std::strchr(only, 'j')) {
        // Walks leave out what cannot have changed (rests). Every light of every frame is added up; the same flight with g_never_rest
        // (LG_NEVER_REST) must give the same list (LG_SAME_AS: the one to compare with).
        g_never_rest = std::getenv("LG_NEVER_REST") != nullptr;
        std::vector<std::string> list;
        size_t most = 0;
        auto look = [&](const char* part) {
            struct Sum { uint64_t h = 0; size_t n = 0; } sum;
            fake::each_light([](const fake::LightCall& l, void* ref) {
                if (l.hidden_by || l.cd <= 1) return;
                const int64_t v[4] = {std::llround(l.x * 100), std::llround(l.y * 100), std::llround(l.z * 100), (int64_t)std::llround(l.cd * 100) << 24 | l.r << 16 | l.g << 8 | l.b};
                uint64_t h = 1469598103934665603ull;
                for (int64_t k : v) { h ^= (uint64_t)k; h *= 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
                ((Sum*)ref)->h += h; ++((Sum*)ref)->n;
            }, &sum);
            char line[96];
            std::snprintf(line, sizeof line, "%s %zu %016llx", part, sum.n, (unsigned long long)sum.h);
            list.push_back(line);
            most = std::max(most, sum.n);
        };
        double x = 0, y = 2500, z = 0, heading = 90;
        auto go = [&](const char* part, double seconds, double vx, double vy, double vz, double turn, bool craft) {
            for (double t = 0; t < seconds; t += kFrame) {
                x += vx * kFrame; y += vy * kFrame; z += vz * kFrame; heading += turn * kFrame;
                if (craft) {
                    fake::set("sim/flightmodel/position/local_x", x); fake::set("sim/flightmodel/position/local_y", y); fake::set("sim/flightmodel/position/local_z", z);
                    fake::set("sim/flightmodel/position/y_agl", y);
                }
                fake::set("sim/graphics/view/view_heading", heading);
                cam(x, y, z);
                frame(kFrame);
                look(part);
            }
        };
        fake::set("sim/graphics/view/view_pitch", -8);
        go("still", 2, 0, 0, 0, 0, true);
        go("turn", 2, 0, 0, 0, 120, true);
        go("fly", 8, 250, 0, 0, 0, true);
        go("turn-fly", 3, 250, 0, 40, 60, true);
        go("climb", 4, 200, 400, 0, 0, true);
        go("down", 3, -250, -800, 0, 0, true);
        go("still-2", 1, 0, 0, 0, 0, true);
        go("swing", 3, 1500, 200, 1500, 30, false);
        go("swing-back", 3, -1500, -200, -1500, -30, false);
        Settings s = g_set;
        s.bright = 1.3f;
        apply_settings(s);
        go("brighter", 4, 0, 0, 0, 0, true);
        s.quality = 1;
        apply_settings(s);
        go("medium", 4, 250, 0, 0, 0, true);
        go("still-3", 2, 0, 0, 0, 0, true);
        // A look through the zoom makes no files new; a view that stays another one does, once, and only the far ones.
        auto near_files = [] { std::vector<uint16_t> v; for (const Cell& c : g_cells) for (int b = 0; b < kFarBand; ++b) v.push_back(c.wg[b]); return v; };
        const float wide0 = g_wide;
        const uint16_t gen = g_wgen;
        fake::set("sim/graphics/view/field_of_view_deg", 40);
        go("zoom", 5, 0, 0, 0, 0, true);
        fake::set("sim/graphics/view/field_of_view_deg", fov);
        go("zoom-back", 1, 0, 0, 0, 0, true);
        check(g_wgen == gen && g_wide == wide0, "a look through the zoom makes no files new");
        const auto near0 = near_files();
        fake::set("sim/graphics/view/field_of_view_deg", 40);
        go("narrow", kWideS + 3, 0, 0, 0, 0, true);
        check(wide0 < 0.5f && g_wgen == gen + 1 && g_wide == 1, "one that stays narrower makes the far lights stronger, once");
        check(near_files() == near0, "and only those");
        g_never_rest = false;
        std::ofstream f(root / "frames.txt");
        for (const auto& l : list) f << l << "\n";
        std::printf("%zu frames added up, at most %zu lights\n", list.size(), most);
        check(list.size() > 400 && most > 300000, "the town is there all the way");
        if (const char* other = std::getenv("LG_SAME_AS")) {
            std::ifstream in(other);
            std::string l;
            size_t i = 0, bad = 0;
            for (; std::getline(in, l); ++i) if (i >= list.size() || l != list[i]) { if (!bad++) std::printf("first difference in frame %zu: %s, not %s\n", i, i < list.size() ? list[i].c_str() : "-", l.c_str()); }
            check(i == list.size() && !bad, "the same lights in every frame, whether walks leave out what cannot have changed or not");
        }
    }
    // What other threads log waits for the main thread, and nothing of it is lost.
    std::thread([] { lg::log("said by thread %d", 2); }).join();
    check(fake::log_text.find("said by thread 2") == std::string::npos, "a line from another thread waits");
    frame(kFrame);
    check(fake::log_text.find("LumenGrid: said by thread 2\n") != std::string::npos && fake::log_text.find("airports: ") != std::string::npos, "and is in the log after the next frame");
    std::thread([] { lg::log("said at the end"); }).join();
    XPluginDisable();
    XPluginStop();
    check(fake::log_text.find("said at the end") != std::string::npos, "nothing is lost when the plugin stops");
    check(fake::off_main.empty(), "X-Plane is only called from its main thread");
    check(!fs::exists(plug / "generated_old1") && !fs::exists(plug / "generated_old2"), "the light files of earlier flights are deleted");
    check(fs::exists(plug / "generated/notes.txt") && fs::exists(plug / "generated_old_pictures/one.txt"), "and nothing else is");
    std::ofstream(root / "log.txt") << fake::log_text;
    fs::remove_all(plug / "generated", ec);
    std::printf(fails ? "flight: %d FAILED\n" : "flight: all passed\n", fails);
    return fails != 0;
}
