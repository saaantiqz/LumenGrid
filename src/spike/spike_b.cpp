// LumenGrid checkpoint-1 spike, path B: X-Plane draws the lamps (haze, fog, HDR, depth all native).
// 100,000 test lamps on a 20 x 20 km grid over Inglewood/KLAX, in 100 chunks of 2 x 2 km.
// Modes (menu):  Off  |  B1 = one photometric LIGHT_PARAM per lamp  |  B2 = emissive octahedra in
// distance bands (GLOBAL_luminance in cd/m^2, energy-conserving sizes)  |  Hybrid = B1 lights within
// 2.5 km of each chunk, B2 bands beyond. B2 meshes hide by day through a per-instance dataref.
// Measures X-Plane's whole main-thread CPU per frame (QueryThreadCycleTime), frame time, GPU time.
// Built and optimized by Claude. All code original.

#include <XPLMDataAccess.h>
#include <XPLMGraphics.h>
#include <XPLMInstance.h>
#include <XPLMMenus.h>
#include <XPLMPlanes.h>
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMScenery.h>
#include <XPLMUtilities.h>

#include "common/geo.h"
#include "common/log.h"
#include "common/xp_orient.h"
#include "spike/lamp_obj.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace lg;
using geo::Vec3;

namespace {

// ---- layout -----------------------------------------------------------------------------------
constexpr double kCenterLat = 33.95, kCenterLon = -118.33;
constexpr double kRegion = 20000.0, kStreetGap = 200.0, kLampGap = 40.0, kLampHeight = 8.0;
constexpr int kChunksPerSide = 10;
constexpr float kHybridSplit = 2500.0f;  // = default_bands()[0].far_m
constexpr double kChunk = kRegion / kChunksPerSide;
constexpr double kIntensityCd = 14500.0;  // X-Plane's own LPS_street_light billboard, for A/B matching

struct Lamp {
    double lat, lon;
    float elev = 0;  // terrain MSL from probe
    uint8_t color, level;
    uint16_t street_pos;
    uint8_t chunk;
};
std::vector<Lamp> g_lamps;
size_t g_probed = 0;
double g_probe_ms = 0;

struct Chunk {
    double lat, lon, h;  // OBJ origin
    XPLMObjectRef b1 = nullptr, b1near = nullptr;
    XPLMObjectRef b2[4] = {};
    size_t n_lamps = 0;
};
Chunk g_chunks[kChunksPerSide * kChunksPerSide];
std::vector<spike::Band> g_bands = spike::default_bands();

enum Mode { MODE_OFF = 0, MODE_B1 = 1, MODE_B2 = 2, MODE_HYB = 3, MODE_COUNT };
const char* kModeName[] = {"OFF", "B1_lights", "B2_mesh", "Hybrid"};
int g_mode = MODE_OFF;
struct Inst { XPLMInstanceRef ref; XPLMDrawInfoDouble_t pose; bool day_dref; };
std::vector<Inst> g_instances;
float g_day = -1;  // value last sent to the instances

// stages: 0 idle, 1 probing, 2 generating (worker), 3 loading objects, 4 ready, -1 failed
std::atomic<int> g_stage{0};
std::thread g_worker;
struct LoadJob { std::string path; XPLMObjectRef* slot; };
std::vector<LoadJob> g_load_queue;
size_t g_load_next = 0;
std::atomic<int> g_loads_pending{0};
int g_loads_failed = 0;
double g_load_t0 = 0;
float g_load_worst_frame_ms = 0, g_load_worst_cpu_ms = 0;
constexpr int kMaxLoadsInFlight = 4;
std::string g_dir, g_rel_dir;  // plugin folder (absolute) and generated/ relative to X-Plane root
double g_gen_ms = 0;
size_t g_gen_bytes = 0;

XPLMProbeRef g_probe = nullptr;
XPLMFlightLoopID g_loop = nullptr;
XPLMMenuID g_menu = nullptr;
int g_mi_mode[MODE_COUNT] = {};
XPLMDataRef dr_zulu, dr_gpu, dr_fr_smooth, dr_vis, dr_paused, dr_sun;

// ---- timing -------------------------------------------------------------------------------------
double qpc_us() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}
std::atomic<double> g_tsc_hz{0};  // calibrated on a worker thread (no main-thread sleep)
HANDLE g_main_thread = nullptr;

struct Sample { float main_cpu_ms, frame_ms, gpu_ms, plugin_us; };
std::vector<Sample> g_win;
double g_last_frame_qpc = 0;
ULONG64 g_last_cycles = 0;

// Benchmark: 3 rounds of OFF, B1, Hybrid, B2; 12 s each, first 4 s of each discarded.
struct Bench { bool running = false; int step = 0; double t0 = 0; std::vector<Sample> acc; std::vector<float> p50[MODE_COUNT], p95[MODE_COUNT]; };
Bench g_bench;
const int kBenchModes[] = {MODE_OFF, MODE_B1, MODE_HYB, MODE_B2, MODE_OFF, MODE_B1, MODE_HYB, MODE_B2, MODE_OFF, MODE_B1, MODE_HYB, MODE_B2};
std::vector<std::string> g_csv;

// ---- lamp plan ----------------------------------------------------------------------------------
uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}

void build_plan() {
    Vec3 e, n, u;
    geo::enu_axes(kCenterLat, kCenterLon, e, n, u);
    Vec3 anchor = geo::to_ecef(kCenterLat, kCenterLon, 0);
    const double h = kRegion / 2;
    g_lamps.clear();
    auto add = [&](double x, double y, uint16_t pos) {
        Lamp l;
        double hh;
        geo::from_ecef(anchor + e * x + n * y, l.lat, l.lon, hh);
        int cx = std::clamp((int)((x + h) / kChunk), 0, kChunksPerSide - 1);
        int cy = std::clamp((int)((y + h) / kChunk), 0, kChunksPerSide - 1);
        l.chunk = (uint8_t)(cy * kChunksPerSide + cx);
        // ~2 km districts: 30 % HPS, 10 % LED 3000 K, 60 % LED 4000 K (LA-like mix); per-lamp brightness level.
        uint32_t d = hash32((uint32_t)((int)std::floor((x + h) / 2000) * 73856093) ^ (uint32_t)((int)std::floor((y + h) / 2000) * 19349663));
        uint32_t m = d % 10;
        l.color = (uint8_t)(m < 3 ? 0 : m < 4 ? 1 : 2);
        l.level = (uint8_t)(hash32((uint32_t)(x * 7.0) ^ (uint32_t)(y * 13.0) * 2654435761u) & 3);
        l.street_pos = pos;
        g_lamps.push_back(l);
    };
    for (double y = -h; y < h; y += kStreetGap) {
        uint16_t pos = 0;
        for (double x = -h; x < h; x += kLampGap) add(x, y, pos++);
    }
    for (double x = -h + kStreetGap / 2; x < h; x += kStreetGap) {
        uint16_t pos = 0;
        for (double y = -h; y < h; y += kLampGap) add(x, y, pos++);
    }
}

bool probe_some(double budget_us) {
    double t0 = qpc_us();
    XPLMProbeInfo_t info;
    info.structSize = sizeof info;
    while (g_probed < g_lamps.size()) {
        Lamp& l = g_lamps[g_probed];
        double x, y, z;
        XPLMWorldToLocal(l.lat, l.lon, 0, &x, &y, &z);
        if (XPLMProbeTerrainXYZ(g_probe, (float)x, (float)y, (float)z, &info) != xplm_ProbeHitTerrain) break;
        double la, lo, alt;
        XPLMLocalToWorld(info.locationX, info.locationY, info.locationZ, &la, &lo, &alt);
        l.elev = (float)alt;
        ++g_probed;
        if (qpc_us() - t0 > budget_us) break;
    }
    g_probe_ms += (qpc_us() - t0) / 1000.0;
    return g_probed >= g_lamps.size();
}

// ---- generation (worker thread: pure math + file writes, no XPLM calls) -------------------------
void generate_worker() {
    double t0 = qpc_us();
    std::string gen = g_dir + "generated\\";
    CreateDirectoryA(gen.c_str(), nullptr);
    bool ok = spike::write_palette_textures(gen);
    std::vector<std::vector<spike::ObjLamp>> per(std::size(g_chunks));
    // Chunk origin: chunk centre at mean lamp height.
    std::vector<double> sum_lat(std::size(g_chunks)), sum_lon(std::size(g_chunks)), sum_h(std::size(g_chunks));
    std::vector<size_t> cnt(std::size(g_chunks));
    for (auto& l : g_lamps) { sum_lat[l.chunk] += l.lat; sum_lon[l.chunk] += l.lon; sum_h[l.chunk] += l.elev + kLampHeight; ++cnt[l.chunk]; }
    for (size_t c = 0; c < std::size(g_chunks); ++c) {
        if (!cnt[c]) continue;
        g_chunks[c].lat = sum_lat[c] / cnt[c];
        g_chunks[c].lon = sum_lon[c] / cnt[c];
        g_chunks[c].h = sum_h[c] / cnt[c];
        g_chunks[c].n_lamps = cnt[c];
    }
    for (auto& l : g_lamps) {
        const Chunk& c = g_chunks[l.chunk];
        Vec3 e, n, u;
        geo::enu_axes(c.lat, c.lon, e, n, u);
        Vec3 d = geo::to_ecef(l.lat, l.lon, l.elev + kLampHeight) - geo::to_ecef(c.lat, c.lon, c.h);
        per[l.chunk].push_back({(float)d.dot(e), (float)d.dot(u), (float)-d.dot(n), l.color, l.level, l.street_pos});
    }
    size_t bytes = 0;
    auto fsize = [](const std::string& p) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        return GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &a) ? (size_t)a.nFileSizeLow : (size_t)0;
    };
    for (size_t c = 0; c < std::size(g_chunks) && ok; ++c) {
        char name[64];
        std::snprintf(name, sizeof name, "c%02zu_b1.obj", c);
        ok = ok && spike::write_b1_lights_obj(gen + name, per[c], kIntensityCd);
        bytes += fsize(gen + name);
        std::snprintf(name, sizeof name, "c%02zu_b1near.obj", c);
        ok = ok && spike::write_b1_lights_obj(gen + name, per[c], kIntensityCd, kHybridSplit);
        bytes += fsize(gen + name);
        for (size_t b = 0; b < g_bands.size() && ok; ++b) {
            std::snprintf(name, sizeof name, "c%02zu_b2_%zu.obj", c, b);
            ok = spike::write_b2_mesh_obj(gen + name, per[c], g_bands[b], kIntensityCd) > 0;
            bytes += fsize(gen + name);
        }
    }
    g_gen_ms = (qpc_us() - t0) / 1000.0;
    g_gen_bytes = bytes;
    g_stage = ok ? 3 : -1;
}

// ---- object loading and instances (main thread) -------------------------------------------------
void loaded_cb(XPLMObjectRef obj, void* ref) {
    XPLMObjectRef* slot = (XPLMObjectRef*)ref;
    *slot = obj;
    if (!obj) ++g_loads_failed;
    --g_loads_pending;
}

void queue_loads() {
    g_load_queue.clear();
    g_load_next = 0;
    for (size_t c = 0; c < std::size(g_chunks); ++c) {
        if (!g_chunks[c].n_lamps) continue;
        char p[512];
        std::snprintf(p, sizeof p, "%sc%02zu_b1.obj", g_rel_dir.c_str(), c);
        g_load_queue.push_back({p, &g_chunks[c].b1});
        std::snprintf(p, sizeof p, "%sc%02zu_b1near.obj", g_rel_dir.c_str(), c);
        g_load_queue.push_back({p, &g_chunks[c].b1near});
        for (size_t b = 0; b < g_bands.size(); ++b) {
            std::snprintf(p, sizeof p, "%sc%02zu_b2_%zu.obj", g_rel_dir.c_str(), c, b);
            g_load_queue.push_back({p, &g_chunks[c].b2[b]});
        }
    }
}

// A few objects in flight at a time, so X-Plane never has to swallow hundreds of files in one frame.
bool pump_loads() {
    while (g_loads_pending < kMaxLoadsInFlight && g_load_next < g_load_queue.size()) {
        LoadJob& j = g_load_queue[g_load_next++];
        ++g_loads_pending;
        XPLMLoadObjectAsync(j.path.c_str(), loaded_cb, j.slot);
    }
    return g_load_next >= g_load_queue.size() && g_loads_pending == 0;
}

// Instance pose for a chunk: exact position from XPLMWorldToLocal; rotation = the chunk's ENU axes
// mapped into local coordinates (finite differences over +-1 km), decomposed to heading/pitch/roll.
XPLMDrawInfoDouble_t chunk_pose(const Chunk& c, double* err_m) {
    double x, y, z;
    XPLMWorldToLocal(c.lat, c.lon, c.h, &x, &y, &z);
    Vec3 e, n, u;
    geo::enu_axes(c.lat, c.lon, e, n, u);
    Vec3 O = geo::to_ecef(c.lat, c.lon, c.h);
    auto w2l = [](const Vec3& p) {
        double la, lo, hh, a, b, d;
        geo::from_ecef(p, la, lo, hh);
        XPLMWorldToLocal(la, lo, hh, &a, &b, &d);
        return Vec3{a, b, d};
    };
    const double s = 1000.0;
    Vec3 ax[3] = {e, u, n * -1.0};  // OBJ x, y, z axes in ECEF
    geo::Mat3 R;
    for (int k = 0; k < 3; ++k) {
        Vec3 d = (w2l(O + ax[k] * s) - w2l(O - ax[k] * s)) * (1.0 / (2 * s));
        R.m[k][0] = d.x; R.m[k][1] = d.y; R.m[k][2] = d.z;
    }
    orient::HPR hpr = orient::decompose(R);
    if (err_m) {  // check: a point 2 km east/north of the chunk origin, via pose vs exact
        geo::Mat3 Rq = orient::compose(hpr);
        Vec3 p_obj{2000, 0, -2000};
        Vec3 via = Vec3{x, y, z} + Rq.apply(p_obj);
        Vec3 exact = w2l(O + e * 2000.0 + n * 2000.0);
        *err_m = (via - exact).len();
    }
    XPLMDrawInfoDouble_t di;
    di.structSize = sizeof di;
    di.x = x; di.y = y; di.z = z;
    di.heading = hpr.heading_deg;
    di.pitch = hpr.pitch_deg;
    di.roll = hpr.roll_deg;
    return di;
}

void set_mode(int m);
void dump_csv();

void clear_instances() {
    for (auto& i : g_instances) XPLMDestroyInstance(i.ref);
    g_instances.clear();
}

bool is_day() { return dr_sun && XPLMGetDataf(dr_sun) > -3.0f; }  // sun above -3 deg: street lights off

void push_day_flag(bool force) {
    float day = is_day() ? 1.0f : 0.0f;
    if (!force && day == g_day) return;
    g_day = day;
    for (auto& i : g_instances)
        if (i.day_dref) XPLMInstanceSetPositionDouble(i.ref, &i.pose, &day);
}

void set_mode(int m) {
    if (g_stage != 4 && m != MODE_OFF) {
        log("spike-b: lamps not ready yet (stage %d, probed %zu/%zu) - mode stays %s", g_stage.load(), g_probed, g_lamps.size(), kModeName[g_mode]);
        return;
    }
    double t0 = qpc_us();
    clear_instances();
    g_mode = m;
    const char* no_drefs[] = {nullptr};
    const char* day_drefs[] = {spike::kDayDataref, nullptr};
    float day = is_day() ? 1.0f : 0.0f;
    g_day = day;
    double worst = 0;
    size_t lamps = 0;
    for (auto& c : g_chunks) {
        if (!c.n_lamps || m == MODE_OFF) continue;
        double err = 0;
        XPLMDrawInfoDouble_t pose = chunk_pose(c, &err);
        worst = std::max(worst, err);
        auto add = [&](XPLMObjectRef o, bool mesh) {
            if (!o) return;
            XPLMInstanceRef inst = XPLMCreateInstance(o, mesh ? day_drefs : no_drefs);
            XPLMInstanceSetAutoShift(inst);
            XPLMInstanceSetPositionDouble(inst, &pose, mesh ? &day : nullptr);
            g_instances.push_back({inst, pose, mesh});
        };
        if (m == MODE_B1) add(c.b1, false);
        if (m == MODE_HYB) add(c.b1near, false);
        if (m == MODE_B2 || m == MODE_HYB)
            for (size_t b = (m == MODE_HYB ? 1 : 0); b < std::size(c.b2); ++b) add(c.b2[b], true);
        lamps += c.n_lamps;
    }
    for (int i = 0; i < MODE_COUNT; ++i) XPLMCheckMenuItem(g_menu, g_mi_mode[i], i == m ? xplm_Menu_Checked : xplm_Menu_Unchecked);
    log("spike-b: mode %s: %zu instances, %zu lamps, pose error max %.3f m, switch took %.0f us", kModeName[m], g_instances.size(), lamps, worst,
        qpc_us() - t0);
}

// ---- per-frame ----------------------------------------------------------------------------------
float pctl(std::vector<float> v, double q) {
    if (v.empty()) return 0;
    size_t k = std::min(v.size() - 1, (size_t)(q * (v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

std::string summarize(const char* label, const std::vector<Sample>& s) {
    std::vector<float> cpu, fr, gpu, pl;
    for (auto& x : s) { cpu.push_back(x.main_cpu_ms); fr.push_back(x.frame_ms); gpu.push_back(x.gpu_ms); pl.push_back(x.plugin_us); }
    auto avg = [](const std::vector<float>& v) { double a = 0; for (float f : v) a += f; return v.empty() ? 0.0 : a / v.size(); };
    char buf[400];
    std::snprintf(buf, sizeof buf, "%s,%zu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f", label, s.size(), avg(cpu), pctl(cpu, 0.5), pctl(cpu, 0.95), avg(fr),
                  pctl(fr, 0.95), avg(gpu), avg(pl), *std::max_element(pl.begin(), pl.end()));
    return buf;
}

float loop_cb(float, float, int, void*) {
    double t_start = qpc_us();
    // Whole X-Plane main-thread CPU since the previous frame (excludes time the thread was asleep).
    ULONG64 cyc = 0;
    QueryThreadCycleTime(g_main_thread, &cyc);
    double hz = g_tsc_hz.load();
    Sample s{};
    if (g_last_frame_qpc > 0 && hz > 0) {
        s.main_cpu_ms = (float)((cyc - g_last_cycles) / hz * 1000.0);
        s.frame_ms = (float)((t_start - g_last_frame_qpc) / 1000.0);
        s.gpu_ms = XPLMGetDataf(dr_gpu) * 1000.0f;
    }
    g_last_cycles = cyc;
    g_last_frame_qpc = t_start;

    // Pipeline: probe -> generate (worker) -> load (async) -> ready.
    if (g_stage == 1 && probe_some(2000.0)) {
        log("spike-b: placed %zu lamps on terrain (%.0f ms main-thread total, budget 2 ms/frame). Generating OBJs...", g_lamps.size(), g_probe_ms);
        g_stage = 2;
        g_worker = std::thread(generate_worker);
    }
    if (g_stage == 3 && g_worker.joinable()) {
        g_worker.join();
        log("spike-b: generated OBJs in %.0f ms on worker, %.1f MB on disk. Loading...", g_gen_ms, g_gen_bytes / 1048576.0);
        g_rel_dir = "Resources/plugins/LumenGridSpike/generated/";
        queue_loads();
        g_load_t0 = qpc_us();
        g_stage = 31;
    }
    if (g_stage == -1 && g_worker.joinable()) { g_worker.join(); log("spike-b: OBJ generation FAILED (disk?) - spike stays off"); }
    if (g_stage == 31) {
        g_load_worst_frame_ms = std::max(g_load_worst_frame_ms, s.frame_ms);
        g_load_worst_cpu_ms = std::max(g_load_worst_cpu_ms, s.main_cpu_ms);
        if (pump_loads()) {
            g_stage = 4;
            log("spike-b: %zu objects loaded in %.1f s (%d failed, %d at a time); worst frame while loading %.1f ms, worst main-thread CPU %.1f ms. Ready.",
                g_load_queue.size(), (qpc_us() - g_load_t0) / 1e6, g_loads_failed, kMaxLoadsInFlight, g_load_worst_frame_ms, g_load_worst_cpu_ms);
        }
    }
    static double last_day_check = 0;
    if (t_start - last_day_check > 1e6) { last_day_check = t_start; push_day_flag(false); }

    // Benchmark driver.
    if (g_bench.running) {
        double t = (t_start - g_bench.t0) / 1e6;
        if (t > 4.0 && s.frame_ms > 0) g_bench.acc.push_back(s);
        if (t > 12.0) {
            int bm = kBenchModes[g_bench.step];
            std::string row = summarize(kModeName[bm], g_bench.acc);
            g_csv.push_back(row);
            log("spike-b: BENCH round %d %s", g_bench.step / 4 + 1, row.c_str());
            std::vector<float> cpu;
            for (auto& x : g_bench.acc) cpu.push_back(x.main_cpu_ms);
            g_bench.p50[bm].push_back(pctl(cpu, 0.5));
            g_bench.p95[bm].push_back(pctl(cpu, 0.95));
            g_bench.acc.clear();
            if (++g_bench.step >= (int)std::size(kBenchModes)) {
                g_bench.running = false;
                set_mode(MODE_OFF);
                log("spike-b: benchmark finished (columns: mode,frames,main_cpu_ms_avg,p50,p95,frame_ms_avg,frame_p95,gpu_ms_avg,plugin_us_avg,plugin_us_max)");
                float off50 = pctl(g_bench.p50[MODE_OFF], 0.5), off95 = pctl(g_bench.p95[MODE_OFF], 0.5);
                for (int m = 0; m < MODE_COUNT; ++m) {
                    if (g_bench.p50[m].empty()) continue;
                    float m50 = pctl(g_bench.p50[m], 0.5), m95 = pctl(g_bench.p95[m], 0.5);
                    char buf[200];
                    std::snprintf(buf, sizeof buf, "SUMMARY,%s,rounds=%zu,median_of_p50=%.2f,delta_vs_off=%+.2f,median_of_p95=%.2f,delta_p95=%+.2f", kModeName[m],
                                  g_bench.p50[m].size(), m50, m50 - off50, m95, m95 - off95);
                    g_csv.push_back(buf);
                    log("spike-b: %s", buf);
                }
                dump_csv();
            } else {
                set_mode(kBenchModes[g_bench.step]);
                g_bench.t0 = qpc_us();
            }
        }
    }

    s.plugin_us = (float)(qpc_us() - t_start);
    if (s.frame_ms > 0) g_win.push_back(s);
    static double last_log = qpc_us();
    if (qpc_us() - last_log > 5e6 && !g_win.empty()) {
        last_log = qpc_us();
        log("spike-b: [%s] %s | stage=%d probed=%zu", kModeName[g_mode], summarize("5s", g_win).c_str(), g_stage.load(), g_probed);
        g_win.clear();
    }
    return -1.0f;
}

// ---- menu ---------------------------------------------------------------------------------------
enum { M_OFF = 1, M_B1, M_B2, M_HYB, M_BENCH, M_DUMP, M_G500, M_G2000, M_G5000, M_G11000 };

void dump_csv() {
    std::string path = g_dir + "spike_b_bench.csv";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fputs("mode,frames,main_cpu_ms_avg,main_cpu_ms_p50,main_cpu_ms_p95,frame_ms_avg,frame_ms_p95,gpu_ms_avg,plugin_us_avg,plugin_us_max\n", f);
    for (auto& r : g_csv) { std::fputs(r.c_str(), f); std::fputc('\n', f); }
    std::fclose(f);
    log("spike-b: wrote %s", path.c_str());
}

void goto_view(double alt_m) {
    XPLMPlaceUserAtLocation(kCenterLat, kCenterLon - 0.16, (float)alt_m, 90.0f, 0.0f);
    XPLMSetDataf(dr_zulu, 6 * 3600.0f);  // 22:00 PST
    log("spike-b: placed user at %.0f m, 15 km west of the grid, facing east, 22:00 local", alt_m);
}

void menu_cb(void*, void* item) {
    switch ((intptr_t)item) {
        case M_OFF: g_bench.running = false; set_mode(MODE_OFF); break;
        case M_B1: g_bench.running = false; set_mode(MODE_B1); break;
        case M_B2: g_bench.running = false; set_mode(MODE_B2); break;
        case M_HYB: g_bench.running = false; set_mode(MODE_HYB); break;
        case M_BENCH:
            if (g_stage != 4) { log("spike-b: benchmark needs the lamps ready (stage %d)", g_stage.load()); break; }
            g_bench = Bench{};
            g_bench.running = true;
            g_bench.t0 = qpc_us();
            set_mode(kBenchModes[0]);
            log("spike-b: benchmark started: 3 rounds of OFF, B1, Hybrid, B2 - 12 s each. Don't touch anything for 2.5 minutes.");
            break;
        case M_DUMP: dump_csv(); break;
        case M_G500: goto_view(500); break;
        case M_G2000: goto_view(2000); break;
        case M_G5000: goto_view(5000); break;
        case M_G11000: goto_view(11000); break;
    }
}

}  // namespace

// ---- plugin entry points ------------------------------------------------------------------------
PLUGIN_API int XPluginStart(char* name, char* sig, char* desc) {
    std::strcpy(name, "LumenGrid Spike");
    std::strcpy(sig, "claude.lumengrid.spike");
    std::strcpy(desc, "LumenGrid checkpoint-1 test, path B: 100k lamps drawn by X-Plane. Built and optimized by Claude.");
    XPLMEnableFeature("XPLM_USE_NATIVE_PATHS", 1);
    log_banner("LumenGrid Spike (path B, fixed B2 + hybrid)", "0.3.0");

    char path[512];
    XPLMGetPluginInfo(XPLMGetMyID(), nullptr, path, nullptr, nullptr);
    g_dir = path;
    for (int i = 0; i < 2; ++i) g_dir = g_dir.substr(0, g_dir.find_last_of("\\/"));
    g_dir += "\\";

    dr_zulu = XPLMFindDataRef("sim/time/zulu_time_sec");
    dr_gpu = XPLMFindDataRef("sim/time/gpu_time_per_frame_sec_approx");
    dr_fr_smooth = XPLMFindDataRef("sim/time/framerate_period");
    dr_vis = XPLMFindDataRef("sim/graphics/view/visibility_effective_m");
    dr_paused = XPLMFindDataRef("sim/time/paused");
    dr_sun = XPLMFindDataRef("sim/graphics/scenery/sun_pitch_degrees");
    if (!dr_zulu || !dr_gpu || !dr_fr_smooth) { log("spike-b: required dataref missing, not starting"); return 0; }

    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    std::thread([] {  // TSC rate, measured off the main thread
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        double q0 = qpc_us();
        unsigned long long c0 = __rdtsc();
        Sleep(200);
        g_tsc_hz = (double)(__rdtsc() - c0) / ((qpc_us() - q0) / 1e6);
    }).detach();

    g_probe = XPLMCreateProbe(xplm_ProbeY);

    int top = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "LumenGrid Spike", nullptr, 0);
    g_menu = XPLMCreateMenu("LumenGrid Spike", XPLMFindPluginsMenu(), top, menu_cb, nullptr);
    XPLMAppendMenuItem(g_menu, "Go to view: 500 m, night", (void*)M_G500, 0);
    XPLMAppendMenuItem(g_menu, "Go to view: 2,000 m, night", (void*)M_G2000, 0);
    XPLMAppendMenuItem(g_menu, "Go to view: 5,000 m, night", (void*)M_G5000, 0);
    XPLMAppendMenuItem(g_menu, "Go to view: 11,000 m, night", (void*)M_G11000, 0);
    XPLMAppendMenuSeparator(g_menu);
    g_mi_mode[0] = XPLMAppendMenuItem(g_menu, "Lamps: OFF", (void*)M_OFF, 0);
    g_mi_mode[1] = XPLMAppendMenuItem(g_menu, "Lamps: B1 (X-Plane lights)", (void*)M_B1, 0);
    g_mi_mode[2] = XPLMAppendMenuItem(g_menu, "Lamps: B2 (glowing mesh, fixed)", (void*)M_B2, 0);
    g_mi_mode[3] = XPLMAppendMenuItem(g_menu, "Lamps: Hybrid (B1 near, B2 far)", (void*)M_HYB, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Run benchmark (2.5 min, hands off)", (void*)M_BENCH, 0);
    XPLMAppendMenuItem(g_menu, "Write spike_b_bench.csv", (void*)M_DUMP, 0);
    XPLMCheckMenuItem(g_menu, g_mi_mode[0], xplm_Menu_Checked);

    build_plan();
    g_stage = 1;  // start placing lamps right away (2 ms per frame budget)
    log("spike-b: %zu lamps planned in %d chunks; placing them on terrain in the background of each frame", g_lamps.size(),
        kChunksPerSide * kChunksPerSide);

    XPLMCreateFlightLoop_t fl{sizeof(XPLMCreateFlightLoop_t), xplm_FlightLoop_Phase_AfterFlightModel, loop_cb, nullptr};
    g_loop = XPLMCreateFlightLoop(&fl);
    XPLMScheduleFlightLoop(g_loop, -1.0f, 1);
    return 1;
}

PLUGIN_API void XPluginStop() {
    clear_instances();
    if (g_worker.joinable()) g_worker.join();
    if (!g_csv.empty()) dump_csv();
    for (auto& c : g_chunks) {
        if (c.b1) XPLMUnloadObject(c.b1);
        if (c.b1near) XPLMUnloadObject(c.b1near);
        for (auto o : c.b2)
            if (o) XPLMUnloadObject(o);
    }
    if (g_loop) XPLMDestroyFlightLoop(g_loop);
    if (g_probe) XPLMDestroyProbe(g_probe);
    if (g_menu) XPLMDestroyMenu(g_menu);
    if (g_main_thread) CloseHandle(g_main_thread);
}

PLUGIN_API int XPluginEnable() { return 1; }
PLUGIN_API void XPluginDisable() { clear_instances(); g_mode = MODE_OFF; }
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int, void*) {}
