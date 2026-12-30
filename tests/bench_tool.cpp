// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// What the plugin costs, and proof that a change left the look alone. The whole plugin in the stand-in for X-Plane, over a real
// installation that is only read; the same places, camera moves and settings in every run.
//   bench_tool <work folder> <X-Plane folder> <LumenGrid_prefs.txt> <scene> <time|exact> <output file> [quality 0..3] [processors]
//   scene: la (a huge city; la-air, la-low, la-high and la-set: a quarter of it each, to run side by side), town (a small one), dark (countryside), route (from one city to the next), paris (a user's flight:
//          11 km up, lights to 340 km, switched off and on)
//          read (seven areas read and built one after the other, without the cache; exact: a sum over all that comes out)
//   time:  real time, 30 frames a second. Cost of every frame on the main thread, work of the other threads, memory, files.
//   exact: a fixed clock, and the workers finish what a frame asks for before the next. One line a frame with the number of
//          lights shown and a sum over every one of them (place, strength, colour), whatever file or instance it comes from:
//          two versions that write the same file show the same picture in every frame. NAME.lights at some places for look_cmp.
// LG_BUSY=n: once everything is loaded, n more threads go through a lot of memory all the time, as X-Plane's own do: waiting for memory is most of what the
// plugin costs in the sim (a user's flight: 9 ms for what takes 1.3 ms here on a PC at rest).
// LG_DEFAULT_SCENERY=1 (read): only what X-Plane comes with, as most users have it; its files are packed.
// LG_NEVER_REST=1: every walk looks at every piece (g_never_rest); in exact mode the file must be the same.
// The first run with an empty work folder reads the scenery ("first load"), later ones the plugin's cache ("second load").
#include "common/platform.h"
namespace plat { double test_now_us(); }
#define now_us test_now_us
#include "../src/spike/spike_stream.cpp"
#undef now_us

#include <filesystem>
#include <fstream>

#include "fake_xp/fake_xplm.h"
#include "look_sim.h"
#ifdef _WIN32
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#endif
#ifdef LG_PROF
#include LG_PROF
#endif

namespace fs = std::filesystem;
static bool t_fixed = false;
static std::atomic<double> t_clock_us{1e9};
namespace plat {  // nothing outside: no web, no clipboard, no windows of the system
double test_now_us() { return t_fixed ? t_clock_us.load() : now_us(); }
bool clipboard_set(const std::string&) { return true; }
bool clipboard_get(std::string&) { return false; }
void open_external(const std::string&) {}
std::string https_get(const char*, const char*, const char*) { return ""; }
}  // namespace plat

namespace {
constexpr double kStep = 1 / 30.0;
struct Pose { double lat = 0, lon = 0, alt = 0, hdg = 0, pitch = 0, fov = 74; };
Pose g_eye, g_plane;
double g_ground = 0;
std::string g_file;
std::FILE* g_f = nullptr;
struct Busy {
    std::vector<std::thread> t;
    std::atomic<bool> quit{false};
    void start(int n) {
        for (int k = 0; k < n; ++k) t.emplace_back([this, k] {
            std::vector<uint64_t> m((96 << 20) / 8, 1);
            uint64_t x = 88172645463325252ull + (uint64_t)k * 7919, sum = 0;
            while (!quit) for (int i = 0; i < 4096; ++i) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; for (int j = 0; j < 4; ++j) sum += m[(x + j * 8) % m.size()]++; }
            if (sum == 1) std::printf(" ");
        });
    }
    void stop() { quit = true; for (auto& x : t) x.join(); t.clear(); }
} g_busy;
std::vector<char> g_other(24 << 20);  // X-Plane uses the processor's cache too between two of our frames

void tell() {
    auto local = [](const Pose& p) { double x, y, z; XPLMWorldToLocal(p.lat, p.lon, p.alt, &x, &y, &z); return Vec3{x, y, z}; };
    const Vec3 c = local(g_eye), a = local(g_plane);
    fake::set("sim/graphics/view/view_x", c.x); fake::set("sim/graphics/view/view_y", c.y); fake::set("sim/graphics/view/view_z", c.z);
    fake::set("sim/graphics/view/view_heading", g_eye.hdg); fake::set("sim/graphics/view/view_pitch", g_eye.pitch); fake::set("sim/graphics/view/view_roll", 0);
    fake::set("sim/graphics/view/field_of_view_deg", g_eye.fov);
    fake::set("sim/graphics/view/window_width", 1920); fake::set("sim/graphics/view/window_height", 1080);
    fake::set("sim/flightmodel/position/local_x", a.x); fake::set("sim/flightmodel/position/local_y", a.y); fake::set("sim/flightmodel/position/local_z", a.z);
    fake::set("sim/flightmodel/position/y_agl", g_plane.alt - g_ground);
    fake::set("sim/flightmodel/position/latitude", g_plane.lat); fake::set("sim/flightmodel/position/longitude", g_plane.lon); fake::set("sim/flightmodel/position/elevation", g_plane.alt);
}

// ---- every light of a frame, whatever order and file ----
struct Sum { uint64_t h = 0; size_t shown = 0; };
void add_light(const fake::LightCall& l, void* ref) {
    if (l.hidden_by || l.cd <= 1) return;  // (1 cd: a reach light, never seen)
    Sum& s = *(Sum*)ref;
    const int64_t v[4] = {std::llround(l.x * 100), std::llround(l.y * 100), std::llround(l.z * 100), (int64_t)std::llround(l.cd * 100) << 24 | l.r << 16 | l.g << 8 | l.b};
    uint64_t h = 1469598103934665603ull;
    for (int64_t k : v) { h ^= (uint64_t)k; h *= 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    s.h += h; ++s.shown;
}
struct Record { float x, y, z, cd; uint8_t r, g, b, pad; };
void save_lights(const std::string& name) {
    std::vector<Record> out;
    fake::each_light([](const fake::LightCall& l, void* ref) { if (!l.hidden_by) ((std::vector<Record>*)ref)->push_back({(float)l.x, (float)-l.z, (float)l.y, l.cd, l.r, l.g, l.b, 0}); }, &out);
    std::sort(out.begin(), out.end(), [](const Record& a, const Record& b) { return std::memcmp(&a, &b, sizeof a) < 0; });
    double x, y, z;
    XPLMWorldToLocal(g_eye.lat, g_eye.lon, g_eye.alt, &x, &y, &z);
    std::ofstream f(g_file + "." + name + ".lights", std::ios::binary);
    const double head[9] = {x, -z, y, g_eye.hdg, g_eye.pitch, 0, g_eye.fov, fake::cfg.lat0, fake::cfg.lon0};
    f.write((const char*)head, sizeof head);
    f.write((const char*)out.data(), (std::streamsize)(out.size() * sizeof(Record)));
}

// ---- the clock and the other threads ----
double thread_us() {  // work of this thread, without what the system gave to others
#ifdef _WIN32
    static const double hz = [] { const double t0 = plat::now_us(); const unsigned long long c0 = __rdtsc(); while (plat::now_us() - t0 < 50000) {} return (double)(__rdtsc() - c0) / (plat::now_us() - t0); }();
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return (double)c / hz;
#else
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
#endif
}
double process_us() {
#ifdef _WIN32
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    return ((double)(((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime))) / 10;
#else
    timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
#endif
}
double heap_mb() {
    double used = 0;
#ifdef _WIN32
    HANDLE all[64];
    const DWORD n = GetProcessHeaps(64, all);
    for (DWORD i = 0; i < n && i < 64; ++i) { HEAP_SUMMARY h{sizeof h}; if (HeapSummary(all[i], 0, &h)) used += h.cbAllocated / 1048576.0; }
#endif
    return used;
}
size_t folder_bytes(const std::string& dir) {
    size_t n = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator i(fs::u8path(dir), ec), end; i != end; i.increment(ec)) if (i->is_regular_file(ec)) n += (size_t)i->file_size(ec);
    return n;
}
void workers_done() {
    for (int i = 0;; ++i) {
        if (flush_jobs()) { std::lock_guard<std::mutex> lk(g_mx); if (g_jobs.empty() && g_jobs_running == 0) return; }
        if (i < 200) std::this_thread::yield(); else std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

// Reading areas, on this thread alone: what the background threads do for a new one.
int read_areas() {
    struct { int lat, lon; } const at[] = {{34, -119}, {33, -118}, {48, 2}, {49, 2}, {51, -1}, {36, -116}, {45, 0}};
    g_cache_read_off = true;
    if (std::getenv("LG_DEFAULT_SCENERY")) g_packs.erase(std::remove_if(g_packs.begin(), g_packs.end(), [](const std::string& p) { return p.find("/Global Scenery/") == std::string::npos; }), g_packs.end());
    double all = 0;
    if (!t_fixed) std::fputs("tile,read_ms,build_ms,lamps\n", g_f);
    int n = 0;
    for (const auto& a : at) {
        Job j;
        j.work = std::make_shared<TileWork>();
        TileWork& w = *j.work;
        w.lat = a.lat; w.lon = a.lon; w.opt = g_opt; w.max_depth = n % 2 ? kFarDepth : kTreeDepth;
        j.type = J_READ; j.lat = a.lat; j.lon = a.lon;
        j.path = "read" + std::to_string(n++);
#ifdef LG_PROF
        prof::start(("read " + std::to_string(a.lat) + " " + std::to_string(a.lon)).c_str());
#endif
        const double t0 = plat::now_us();
        job_read(j);
        const double t1 = plat::now_us();
        const size_t lamps = w.lamps.size();
        uint64_t h = 1469598103934665603ull;
        auto add = [&](const void* p, size_t bytes) { for (size_t i = 0; i < bytes; ++i) h = (h ^ ((const uint8_t*)p)[i]) * 1099511628211ull; };
        auto num = [&](double v) { add(&v, sizeof v); };
        if (t_fixed) {
            for (const auto& l : w.lamps) for (double v : {l.lat, l.lon, (double)l.head_m, (double)l.kind, (double)l.color, (double)l.level, (double)l.far_only, (double)l.road, (double)l.dir, (double)l.step, (double)l.gap, (double)l.block}) num(v);
            for (float v : w.cground) num(v);
            for (const auto& s : w.report) add(s.data(), s.size());
            for (const auto& s : w.deps) add(s.data(), s.size());
            if (w.hills) add(w.hills->low.data(), w.hills->low.size() * sizeof w.hills->low[0]);
            num(w.st.road_km);
            std::fprintf(g_f, "%+d%+d read %zu %016llx\n", a.lat, a.lon, lamps, (unsigned long long)h);
        }
        const double t2 = plat::now_us();
        job_build(j);
        const double t3 = plat::now_us();
#ifdef LG_PROF
        prof::stop();
#endif
        if (t_fixed && w.tree) {
            for (const Node& k : w.tree->nodes) {
                for (double v : {(double)k.level, (double)k.ix, (double)k.iy, (double)k.top, (double)k.radius, (double)k.size_m, (double)k.first_kid, (double)k.n_kids, k.src->lat, k.src->lon, k.src->h}) num(v);
                for (const auto& l : spike::piece_lights(*k.src)) {
                    for (float v : {l.x, l.y, l.z, l.r, l.g, l.b, l.cd, l.cd_far}) add(&v, sizeof v);
                    for (uint8_t v : {l.far_only, l.cls, l.road, l.dir, l.step, l.gap, l.block, l.pal, l.rnd}) add(&v, 1);
                }
            }
            std::fprintf(g_f, "%+d%+d build %zu %016llx\n", a.lat, a.lon, w.tree->nodes.size(), (unsigned long long)h);
        }
        if (!t_fixed) {
            std::fprintf(g_f, "%+d%+d,%.0f,%.0f,%zu\n", a.lat, a.lon, (t1 - t0) / 1000, (t3 - t2) / 1000, lamps);
            std::printf("%+d%+d read %6.0f ms, build %5.0f ms, %zu lamps, %.1f MB\n", a.lat, a.lon, (t1 - t0) / 1000, (t3 - t2) / 1000, lamps, w.tree ? w.tree->lamp_bytes / 1048576.0 : 0.0);
        }
        if (w.tree && !t_fixed) {
            double us[kNumLevels] = {}, most[kNumLevels] = {};
            int count[kNumLevels] = {};
            for (const Node& k : w.tree->nodes) if (k.level <= 5 && count[k.level] < 20) {
                const double from = qpc_us();
                const size_t got = spike::piece_lights(*k.src).size();
                const double b = got ? qpc_us() - from : 0;
                us[k.level] += b; ++count[k.level]; most[k.level] = std::max(most[k.level], b);
            }
            std::printf("   unpacking, avg / most ms:");
            for (int d = 0; d <= 5; ++d) if (count[d]) std::printf("  %d: %.2f / %.2f", d, us[d] / count[d] / 1000, most[d] / 1000);
            std::printf("\n");
        }
        all += t1 - t0 + t3 - t2;
    }
    if (!t_fixed) { std::fprintf(g_f, "all,%.0f\n", all / 1000); std::printf("all %.0f ms\n", all / 1000); }
    return 0;
}

struct Part {
    std::string name;
    std::vector<float> us;  // per frame, work of the main thread
    double wall_max = 0, t0 = 0, other0 = 0, self0 = 0, xp_us = 0;  // xp_us: in the stand-in's own object calls
    size_t writes0 = 0, bytes0 = 0, placed0 = 0;
    fake::ObjCalls calls0{};
} g_part;
size_t all_calls() { return fake::calls.load + fake::calls.unload + fake::calls.create + fake::calls.destroy; }
int g_n = 0;
void frame(double length = kStep) {
    const double w = plat::now_us(), t = thread_us(), r = fake::read_ms;
    fake::frame();
    const double us = thread_us() - t - (fake::read_ms - r) * 1000, wall = plat::now_us() - w;
    g_part.us.push_back((float)us);
    g_part.xp_us += g_xp_frame_us;
    g_part.wall_max = std::max(g_part.wall_max, wall - (fake::read_ms - r) * 1000);
    ++g_n;
    if (t_fixed) {
        workers_done();
        Sum s;
        fake::each_light(add_light, &s);
        std::fprintf(g_f, "%s %zu %zu %016llx\n", g_part.name.c_str(), g_part.us.size(), s.shown, (unsigned long long)s.h);
        t_clock_us = t_clock_us + length * 1e6;
        return;
    }
    for (size_t i = 0; i < g_other.size(); i += 64) ++g_other[i];
    const double left = length * 1e6 - (plat::now_us() - w);
    if (left > 0) std::this_thread::sleep_for(std::chrono::duration<double, std::micro>(left));
}
void begin_part(const char* name) {
    g_part = Part{};
    g_part.name = name;
    g_part.t0 = plat::now_us(); g_part.other0 = process_us(); g_part.self0 = thread_us();
    g_part.writes0 = g_writes_done; g_part.placed0 = fake::placements; g_part.calls0 = fake::calls;
#ifdef LG_PROF
    prof::start(name);
#endif
}
void end_part() {
#ifdef LG_PROF
    prof::stop();
#endif
    if (t_fixed) { std::printf("%-12s %5zu frames\n", g_part.name.c_str(), g_part.us.size()); std::fflush(stdout); return; }
    const double s = (plat::now_us() - g_part.t0) / 1e6, others = (process_us() - g_part.other0 - (thread_us() - g_part.self0)) / 1e6;
    std::vector<float> v = g_part.us;
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (float x : v) sum += x;
    const size_t n = std::max<size_t>(1, v.size());
    std::vector<fake::DrawnInstance> list;
    double priv = 0, res = 0;
    plat::process_mem_mb(res, priv);
    const auto& c = fake::calls;
    char b[640];
    std::snprintf(b, sizeof b, "%s,%.1f,%zu,%.0f,%.0f,%.0f,%.0f,%.0f,%.2f,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%.0f,%.0f,%.0f,%.0f\n", g_part.name.c_str(), s, v.size(), sum / n, v.empty() ? 0 : v[n / 2], v.empty() ? 0 : v[(size_t)((n - 1) * 0.99)], v.empty() ? 0 : v.back(),
                  g_part.wall_max, others, g_writes_done - g_part.writes0, c.load - g_part.calls0.load, c.create - g_part.calls0.create, c.destroy - g_part.calls0.destroy, fake::placements - g_part.placed0, held_lights(), (size_t)fake::instances, heap_mb(), priv, res, g_part.xp_us / n);
    std::fputs(b, g_f); std::fflush(g_f);
    std::printf("%-10s %6.1f s  main us avg %5.0f p50 %5.0f p99 %6.0f max %6.0f (wall %6.0f, object calls avg %4.0f) | others %6.2f s | files %5zu loads %5zu made %5zu gone %5zu moved %7zu | lights %7zu in %5d | heap %4.0f private %4.0f\n", g_part.name.c_str(), s, sum / n,
                v.empty() ? 0 : v[n / 2], v.empty() ? 0 : v[(size_t)((n - 1) * 0.99)], v.empty() ? 0 : v.back(), g_part.wall_max, g_part.xp_us / n, others, g_writes_done - g_part.writes0, c.load - g_part.calls0.load, c.create - g_part.calls0.create, c.destroy - g_part.calls0.destroy,
                fake::placements - g_part.placed0, held_lights(), fake::instances, heap_mb(), priv);
    std::fflush(stdout);
}
// Until nothing has changed for a while.
void settle(const char* name, double most) {
    begin_part(name);
    auto t = [] { return t_fixed ? g_n * kStep : plat::now_us() / 1e6; };
    const double from = t();
    double quiet = from;
    size_t seen = all_calls();
    while (t() - from < most && t() - quiet < 3) {
        frame(t_fixed ? kStep : 0.012);
        if (all_calls() != seen || fake::instances == 0 || !stream_idle()) { seen = all_calls(); quiet = t(); }
    }
    const double took = quiet - from;
    end_part();
    if (!t_fixed) { std::fprintf(g_f, "%s-ready,%.2f\n", name, took); std::printf("           everything there after %.2f s%s\n", took, t() - from >= most ? " NOT SETTLED" : ""); }
}
void move(Pose& p, double hdg, double m) {
    p.lat += m * std::cos(hdg * geo::kDeg) / 111132; p.lon += m * std::sin(hdg * geo::kDeg) / (111320 * std::cos(p.lat * geo::kDeg));
}
void fly(const char* name, double hdg, double speed, double seconds) {
    begin_part(name);
    for (int i = 0; i < (int)(seconds / kStep); ++i) { move(g_plane, hdg, speed * kStep); move(g_eye, hdg, speed * kStep); tell(); frame(); }
    end_part();
}
void still(const char* name, double seconds) { begin_part(name); for (int i = 0; i < (int)(seconds / kStep); ++i) frame(); end_part(); }
void turn(const char* name, double deg_s, double seconds) { begin_part(name); for (int i = 0; i < (int)(seconds / kStep); ++i) { g_eye.hdg = std::fmod(g_eye.hdg + deg_s * kStep, 360); tell(); frame(); } end_part(); }
void orbit(const char* name, double r, double speed, double seconds) {  // an outside view around the aircraft
    const Pose was = g_eye;
    begin_part(name);
    for (int i = 0; i < (int)(seconds / kStep); ++i) {
        const double w = speed * i * kStep / r;
        g_eye = g_plane;
        move(g_eye, w / geo::kDeg, r);
        g_eye.alt = g_plane.alt + r * 0.3 * std::sin(w * 2); g_eye.hdg = std::fmod(w / geo::kDeg + 180, 360); g_eye.pitch = -10; g_eye.fov = was.fov;
        tell(); frame();
    }
    end_part();
    g_eye = was; g_eye.lat = g_plane.lat; g_eye.lon = g_plane.lon;
    tell();
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 7) { std::printf("usage: see the top of tests/bench_tool.cpp\n"); return 2; }
    const fs::path root = fs::absolute(argv[1]), plug = root / "Resources/plugins/LumenGrid";
    const std::string scene = argv[4], q = argc > 7 ? argv[7] : "3";
    t_fixed = !std::strcmp(argv[5], "exact");
    g_file = argv[6];
#ifdef _WIN32
    timeBeginPeriod(1);  // sleep as long as asked
    if (argc > 8) SetProcessAffinityMask(GetCurrentProcess(), ((DWORD_PTR)1 << std::atoi(argv[8])) - 1);
#endif
    fs::create_directories(plug / "win_x64"); fs::create_directories(plug / "presets"); fs::create_directories(plug / "cache");
    std::string prefs;
    { std::ifstream p(argv[3]); prefs.assign(std::istreambuf_iterator<char>(p), {}); }
    if (const size_t i = prefs.find("quality "); i != std::string::npos) prefs[i + 8] = q[0];
    std::ofstream(plug / "LumenGrid_prefs.txt") << prefs;
    // Los Angeles; Tonopah; the middle of Nevada; Los Angeles towards Las Vegas.
    if (scene.compare(0, 2, "la") == 0) { g_ground = 90; g_plane = {34.0, -118.25, 3000, 0, 0, 74}; }
    else if (scene == "town") { g_ground = 1840; g_plane = {38.02, -117.23, 2700, 0, 0, 74}; }
    else if (scene == "dark") { g_ground = 1900; g_plane = {39.4, -116.0, 5000, 0, 0, 74}; }
    else if (scene == "route") { g_ground = 300; g_plane = {34.3, -117.6, 10668, 0, 0, 74}; }
    else if (scene == "paris") { g_ground = 100; g_plane = {48.95, 2.45, 10668, 0, 0, 74}; }
    else if (scene == "read") g_plane = {48.95, 2.45, 10668, 0, 0, 74};
    else return 2;
    g_eye = g_plane;
    g_eye.pitch = -8; g_eye.hdg = 40;
    fake::cfg.echo = fake::cfg.paint = false;
    fake::cfg.read_objects = t_fixed;
    fake::cfg.plugin_path = (plug / "win_x64/LumenGrid.xpl").u8string();
    fake::cfg.system_path = std::string(argv[2]) + "/";
    fake::cfg.lat0 = std::floor(g_plane.lat) + 0.5; fake::cfg.lon0 = std::floor(g_plane.lon) + 0.5;
    fake::cfg.load_frames = 1;
    fake::cfg.loads_a_frame = 21;
    fake::begin();
    fake::set("sim/graphics/scenery/sun_pitch_degrees", -60); fake::set("sim/graphics/scenery/percent_lights_on", 1);
    fake::set("sim/time/local_time_sec", 23 * 3600); fake::set("sim/graphics/view/visibility_effective_m", 100000);
    tell();
    g_f = std::fopen(g_file.c_str(), "wb");
    if (!g_f) return 2;
    if (!t_fixed) std::fputs("part,seconds,frames,avg_us,p50_us,p99_us,max_us,wall_max_us,others_s,files,loads,made,gone,moved,lights,instances,heap_mb,private_mb,resident_mb,xp_avg_us\n", g_f);
    char a[256], b[256], c[256];
    const double t0 = plat::now_us();
    begin_part("start");
    g_never_rest = std::getenv("LG_NEVER_REST") != nullptr;
    if (XPluginStart(a, b, c) != 1) { std::printf("the plugin does not start\n"); return 1; }
    lg::stream_no_invite();
    XPluginEnable();
    const double start_ms = (plat::now_us() - t0) / 1000;
    for (int i = 0; i < 20000 && !g_scenery_ready; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (scene == "read") {
        read_areas();
        XPluginDisable();
        XPluginStop();
        std::fclose(g_f);
        std::ofstream(root / "log_read.txt") << fake::log_text;
        std::error_code ec;
        fs::remove_all(plug / "generated", ec);
        return 0;
    }
    settle("load", 600);
    if (const char* n = std::getenv("LG_BUSY"); n && !t_fixed) g_busy.start(std::atoi(n));
    if (!t_fixed) { std::fprintf(g_f, "plugin-start-ms,%.1f\n", start_ms); std::printf("           starting the plugin: %.1f ms\n", start_ms); }
    auto mark = [&](const char* name) { if (t_fixed) save_lights(name); };
    mark("start");
    const std::string only = scene.compare(0, 3, "la-") ? "" : scene.substr(3);  // la-air, la-low, la-high, la-set: one part of la alone
    if (only.empty() || only == "air") {
        still("still", 4);
        turn("turn", 90, 6);
        settle("turned", 60);
    }
    if (!only.empty() && only != "air") {}
    else if (scene == "paris") {
        fly("fly", 60, 250, 12);
        turn("turn-fly", 120, 3);
        orbit("orbit-far", 9000, 6000, 6);
        settle("back", 60);
        mark("back");
        still("still2", 4);
        set_on(false);
        still("off", 4);
        fly("fly-off", 60, 250, 8);
        set_on(true);
        settle("on", 60);
        mark("on");
    } else if (scene == "route") {
        fly("fly-fast", 45, 1500, 40);  // over the desert and along Las Vegas, to where the sky glows in the next city
        settle("arrived", 120);
        mark("arrived");
        still("still2", 4);
    } else {
        fly("fly", 0, 130, 8);
        fly("fly-fast", 30, 600, 12);
        settle("flown", 60);
        mark("flown");
        orbit("orbit", 1500, 1000, 9.5);
        orbit("orbit-far", 9000, 6000, 6);
        g_eye.hdg = 200;
        tell();
        settle("back", 60);
        mark("back");
    }
    if (scene == "la" || only == "low") {  // low over the streets, then on the ground
        g_plane.alt = g_eye.alt = 400; g_eye.pitch = -3; tell();
        settle("low", 60);
        mark("low");
        fly("fly-low", 270, 90, 8);
        g_plane.alt = g_eye.alt = g_ground + 4; g_eye.pitch = 0; tell();
        settle("ground", 60);
        mark("ground");
        turn("turn-gnd", 60, 6);
        g_plane.alt = g_eye.alt = 3000; g_eye.pitch = -8; tell();
        settle("up", 60);
    }
    if (scene == "la" || only == "high") {
        // As in a user's flight: high above the city, then switched off, then on again.
        g_plane.alt = g_eye.alt = 28000; g_eye.pitch = -20; tell();
        settle("high", 120);
        mark("high");
        fly("fly-high", 90, 600, 8);
        set_on(false);
        still("off", 4);
        fly("fly-off", 270, 600, 8);
        g_plane.alt = g_eye.alt = 3000; g_eye.pitch = -8; tell();
        settle("off-low", 60);
        still("off-still", 4);
        set_on(true);
        settle("on", 60);
        mark("on");
    }
    if (scene == "la" || only == "set") {
        // Settings: how lights look (files written again), then what is placed (roads read again), and back.
        Settings s = g_set;
        s.bright = 0.7f;
        apply_settings(s);
        settle("set-bright", 120);
        mark("bright");
        s.opt.traffic = 0.3f;
        apply_settings(s);
        settle("set-traffic", 600);
        mark("traffic");
        s.quality = (s.quality + 1) % 4;
        apply_settings(s);
        settle("set-quality", 120);
        mark("quality");
    }
    if (!t_fixed) {
        const size_t gen = folder_bytes((plug / "generated").u8string()), cache = folder_bytes((plug / "cache").u8string());
        std::fprintf(g_f, "light-files-mb,%.1f\ncache-mb,%.1f\n", gen / 1048576.0, cache / 1048576.0);
        std::printf("           light files %.1f MB, cache %.1f MB\n", gen / 1048576.0, cache / 1048576.0);
    }
    g_busy.stop();
    const double t1 = plat::now_us();
#ifdef _WIN32
    FILETIME ft[4];
    GetProcessTimes(GetCurrentProcess(), &ft[0], &ft[1], &ft[2], &ft[3]);
    auto sec = [](const FILETIME& f) { return (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7; };
    std::printf("processor time of the whole run: %.1f s, and %.1f s inside Windows\n", sec(ft[3]), sec(ft[2]));
#endif
    XPluginDisable();
    XPluginStop();
    if (!t_fixed) { std::fprintf(g_f, "plugin-stop-ms,%.1f\n", (plat::now_us() - t1) / 1000); std::printf("           stopping the plugin: %.1f ms, %d instances and %zu objects left\n", (plat::now_us() - t1) / 1000, fake::instances, fake::objects_loaded()); }
    std::fclose(g_f);
    std::ofstream(root / ("log_" + scene + ".txt")) << fake::log_text;
    std::error_code ec;
    fs::remove_all(plug / "generated", ec);
    if (fake::errors) std::printf("%d X-Plane calls misused\n", fake::errors);
    return fake::errors != 0;
}
