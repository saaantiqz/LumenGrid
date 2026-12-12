// LumenGrid checkpoint 3 test: street lamps on the real roads X-Plane draws around Los Angeles.
// Pipeline (no hitch on the sim thread):
//   worker:  scenery_packs.ini + library.txt + DSF road networks + .net lamp rules -> lamps (lat/lon)
//   main:    terrain heights on a 250 m lattice via XPLMProbeTerrainXYZ, 2 ms per frame
//   worker:  2 km chunks, merged distance bands -> per chunk per band: an OBJ of X-Plane photometric
//            lights, and (far bands) an OBJ of small emissive dots ("far carpet")
//   main:    async OBJ loads, one XPLMInstance per chunk holding only the band its distance calls for
// Measured (docs/01): X-Plane's own lights cost ~30-40 ns per visible light per frame on the user's CPU,
// so a whole city of them cannot be cheap; emissive geometry cost ~0.03 ms in the same harness.
// Modes compared by the benchmark:
//   G: X-Plane lights in every band (screen-size merging, the cheapest all-lights version)
//   H: hybrid v2: X-Plane lights within ~6.5 km, far carpet beyond (same merged points, ~1.3 px dots,
//      brightness matched photometrically and adjustable from the menu, hidden by day)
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
#include "lamps/placer.h"
#include "scenery/scenery.h"
#include "spike/lamp_obj.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace lg;
using geo::Vec3;

namespace {

// ---- configuration ------------------------------------------------------------------------------
constexpr double kCenterLat = 33.98, kCenterLon = -118.30, kRadiusM = 30000.0;
constexpr double kChunkM = 2000.0, kLatticeM = 250.0;
// Photometric intensity per lamp kind (cd), level spread 0.85..1.15. Residential matches X-Plane's
// own street-light billboards; primary/highway are brighter fixtures.
constexpr float kKindCd[3] = {14500.0f, 20000.0f, 35500.0f};
// Bands (G): merge cell ~0.8 % of the distance at each band's near edge; every lamp within ~3.5 km.
const std::vector<spike::LodSpec> kBands = {{0, 2500, 0},       {2500, 4000, 20},   {4000, 6500, 32},   {6500, 10000, 50},
                                            {10000, 16000, 80}, {16000, 25000, 125}, {25000, 40000, 200}, {40000, 120000, 320}};
constexpr int kNumBands = 8;
constexpr double kSlackM = 1000.0;  // band choice uses (centre distance - slack): a chunk reaches ~1.4 km past its centre
constexpr int kSplit = 3;           // H: bands >= kSplit are drawn as far carpet
// Carpet dot radius: ~3 px wide at the band's far edge (1920 px across a ~60 deg view: 0.55 mrad/px).
// 1.3 px dots (v0.10.1) read as thin grey specks next to X-Plane's light billboards, which spread over
// several pixels; the dot's intensity is unchanged (its luminance drops with the larger area).
inline float carpet_radius(int b) { return (float)(0.5 * 3.0 * 0.00055 * kBands[b].far_m); }
constexpr const char* kGainDataref = "lumengrid/spike/carpet_gain";

enum Kind { K_LIGHTS = 0, K_CARPET = 1 };
enum Mode { MODE_OFF = -1, MODE_G = 0, MODE_H = 1 };
const char* kModeName[2] = {"G_all_xplane_lights", "H_hybrid_carpet"};
inline const char* mode_name(int m) { return m < 0 ? "OFF" : kModeName[m]; }
inline int kind_of(int mode, int b) { return (mode == MODE_H && b >= kSplit) ? K_CARPET : K_LIGHTS; }

constexpr double kHyst = 0.06;
constexpr int kMaxInFlight = 6;
constexpr double kSwapBudgetUs = 400.0;

// ---- state --------------------------------------------------------------------------------------
std::vector<lamps::RoadLamp> g_lamps;
std::vector<std::string> g_report;
lamps::PlaceStats g_place;
double g_read_ms = 0;

double g_lat0, g_lon0, g_dlat, g_dlon;
std::vector<std::pair<int, int>> g_lat_keys;
std::unordered_map<uint64_t, uint32_t> g_lat_index;
std::vector<float> g_lat_h;
size_t g_probed = 0, g_probe_miss = 0;
double g_probe_ms = 0;
inline uint64_t key(int i, int j) { return ((uint64_t)(uint32_t)(i + (1 << 20)) << 32) | (uint32_t)(j + (1 << 20)); }

struct Chunk {
    double lat, lon, h;
    size_t lamps = 0;
    std::string file[2][kNumBands];
    XPLMObjectRef obj[2][kNumBands] = {};
    bool loading[2][kNumBands] = {};
    uint32_t lights[kNumBands] = {};
    int want = -1, cur_band = -1, cur_kind = -1, tgt_band = -1, tgt_kind = -1;
    XPLMInstanceRef inst = nullptr;
    bool pos_ok = false, pose_ok = false;
    double lx = 0, ly = 0, lz = 0;
    XPLMDrawInfoDouble_t pose{};
    double dist = 1e9;
};
std::vector<Chunk> g_chunks;
size_t g_band_total[kNumBands] = {};
double g_gen_ms = 0, g_gen_mb = 0;

int g_mode = MODE_OFF;
XPLMMenuID g_menu = nullptr;
int g_mi_mode[3] = {};

// Far-carpet brightness: user gain (kCarpetPhysicalGain = photometrically matched) x X-Plane's own
// lights-on fraction (0 by day, ramps at dusk). The value is handed to every carpet instance.
// Start at 4x physical: the user tuned v0.10.1 to 2.83x and it still read dimmer than G.
float g_user_gain = 4.0f * spike::kCarpetPhysicalGain;
float g_gain_sent = -1.0f;

// stages: 1 reading roads (worker), 2 probing heights (main), 3 generating (worker), 4 generated, 41 loading, 5 ready, -1 failed
std::atomic<int> g_stage{0};
std::thread g_worker;
std::string g_dir, g_xp_root, g_rel_dir;

struct LoadJob { size_t chunk; int kind, band; };
std::vector<LoadJob> g_initial_loads;
size_t g_initial_next = 0;
int g_loads_pending = 0, g_loads_failed = 0;
size_t g_loads_done = 0, g_unloads_done = 0, g_swaps = 0, g_origin_shifts = 0, g_unload_cursor = 0;
double g_load_t0 = 0;
float g_load_worst_frame = 0, g_load_worst_ours_us = 0;

XPLMProbeRef g_probe = nullptr;
XPLMFlightLoopID g_loop = nullptr;
XPLMDataRef dr_zulu, dr_gpu, dr_vx, dr_vy, dr_vz, dr_lights_on;
XPLMDataRef g_gain_ref = nullptr;  // our own dataref: X-Plane requires custom object datarefs registered before loading
double g_ref_x = NAN, g_ref_y = 0, g_ref_z = 0;
std::vector<std::pair<double, size_t>> g_changes;  // reused every frame: no allocations in the loop

// ---- timing -------------------------------------------------------------------------------------
double qpc_us() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}
std::atomic<double> g_tsc_hz{0};
HANDLE g_main_thread = nullptr;
struct Sample { float main_cpu_ms, frame_ms, gpu_ms, plugin_us; };
std::vector<Sample> g_win;
double g_last_frame_qpc = 0;
ULONG64 g_last_cycles = 0;

constexpr int kSlots = 3;  // OFF, G, H
struct Bench {
    bool running = false; int step = 0; double t0 = 0; std::vector<Sample> acc;
    std::vector<float> p50[kSlots], p95[kSlots], held[kSlots], plug[kSlots], gpu[kSlots];
};
Bench g_bench;
const int kBenchModes[] = {MODE_OFF, MODE_G, MODE_H, MODE_OFF, MODE_G, MODE_H, MODE_OFF, MODE_G, MODE_H};
constexpr int kBenchSteps = (int)(sizeof kBenchModes / sizeof kBenchModes[0]);
std::vector<std::string> g_csv;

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
                  pctl(fr, 0.95), avg(gpu), avg(pl), pl.empty() ? 0.0f : *std::max_element(pl.begin(), pl.end()));
    return buf;
}

// ---- worker 1: roads -> lamps -------------------------------------------------------------------
void read_roads_worker() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    double t0 = qpc_us();
    auto packs = scen::scenery_pack_order(g_xp_root);
    scen::Library lib;
    lib.load(packs, g_xp_root);
    const double kx = 111320.0 * std::cos(kCenterLat * geo::kDeg), ky = 110574.0;
    auto keep = [&](double la, double lo) {
        double dx = (lo - kCenterLon) * kx, dy = (la - kCenterLat) * ky;
        return dx * dx + dy * dy <= kRadiusM * kRadiusM;
    };
    std::vector<std::pair<std::string, std::shared_ptr<scen::NetDef>>> cache;
    double dlat = kRadiusM / ky, dlon = kRadiusM / kx;
    char buf[200];
    std::snprintf(buf, sizeof buf, "%zu scenery packs, %zu library entries", packs.size(), lib.size());
    g_report.push_back(buf);
    for (int la = (int)std::floor(kCenterLat - dlat); la <= (int)std::floor(kCenterLat + dlat); ++la)
        for (int lo = (int)std::floor(kCenterLon - dlon); lo <= (int)std::floor(kCenterLon + dlon); ++lo) {
            scen::TileReport rep;
            auto nets = scen::gather_tile_networks(la, lo, packs, lib, cache, rep);
            for (auto& n : nets) lamps::place_lamps(n, keep, g_lamps, g_place);
            for (auto& l : rep.lines) g_report.push_back(l);
        }
    g_lat0 = kCenterLat - dlat - 0.01;
    g_lon0 = kCenterLon - dlon - 0.01;
    g_dlat = kLatticeM / ky;
    g_dlon = kLatticeM / kx;
    for (auto& l : g_lamps) {
        int i = (int)std::floor((l.lat - g_lat0) / g_dlat), j = (int)std::floor((l.lon - g_lon0) / g_dlon);
        for (int a = 0; a < 2; ++a)
            for (int b = 0; b < 2; ++b) {
                uint64_t k = key(i + a, j + b);
                if (g_lat_index.emplace(k, (uint32_t)g_lat_keys.size()).second) g_lat_keys.push_back({i + a, j + b});
            }
    }
    g_lat_h.assign(g_lat_keys.size(), 0.0f);
    g_read_ms = (qpc_us() - t0) / 1000.0;
    g_stage = 2;
}

bool probe_some(double budget_us) {
    double t0 = qpc_us();
    XPLMProbeInfo_t info;
    info.structSize = sizeof info;
    while (g_probed < g_lat_keys.size()) {
        auto [i, j] = g_lat_keys[g_probed];
        double x, y, z;
        XPLMWorldToLocal(g_lat0 + i * g_dlat, g_lon0 + j * g_dlon, 0, &x, &y, &z);
        if (XPLMProbeTerrainXYZ(g_probe, (float)x, (float)y, (float)z, &info) == xplm_ProbeHitTerrain) {
            double la, lo, alt;
            XPLMLocalToWorld(info.locationX, info.locationY, info.locationZ, &la, &lo, &alt);
            g_lat_h[g_probed] = (float)alt;
        } else {
            g_lat_h[g_probed] = NAN;
            ++g_probe_miss;
        }
        ++g_probed;
        if ((g_probed & 63) == 0 && qpc_us() - t0 > budget_us) break;
    }
    g_probe_ms += (qpc_us() - t0) / 1000.0;
    return g_probed >= g_lat_keys.size();
}

float lamp_ground(const lamps::RoadLamp& l) {
    double fi = (l.lat - g_lat0) / g_dlat, fj = (l.lon - g_lon0) / g_dlon;
    int i = (int)std::floor(fi), j = (int)std::floor(fj);
    double ti = fi - i, tj = fj - j;
    double h = 0, w = 0;
    for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b) {
            auto it = g_lat_index.find(key(i + a, j + b));
            if (it == g_lat_index.end()) continue;
            float v = g_lat_h[it->second];
            if (std::isnan(v)) continue;
            double wt = (a ? ti : 1 - ti) * (b ? tj : 1 - tj) + 1e-6;
            h += v * wt;
            w += wt;
        }
    return w > 0 ? (float)(h / w) : 0.0f;
}

// ---- worker 2: chunks + OBJs --------------------------------------------------------------------
void generate_worker() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    double t0 = qpc_us();
    std::string gen = g_dir + "generated\\";
    WIN32_FIND_DATAA fd;  // our own scratch folder inside the plugin: clear old files
    HANDLE hf = FindFirstFileA((gen + "*.obj").c_str(), &fd);
    if (hf != INVALID_HANDLE_VALUE) {
        do { DeleteFileA((gen + fd.cFileName).c_str()); } while (FindNextFileA(hf, &fd));
        FindClose(hf);
    }
    CreateDirectoryA(gen.c_str(), nullptr);
    bool ok = spike::write_palette_textures(gen) && spike::write_carpet_texture(gen);

    Vec3 e0, n0, u0;
    geo::enu_axes(kCenterLat, kCenterLon, e0, n0, u0);
    Vec3 anchor = geo::to_ecef(kCenterLat, kCenterLon, 0);
    struct Tmp { double sum_lat = 0, sum_lon = 0, sum_h = 0; std::vector<uint32_t> idx; };
    std::map<std::pair<int, int>, Tmp> bins;
    std::vector<float> ground(g_lamps.size());
    for (uint32_t i = 0; i < g_lamps.size(); ++i) {
        const auto& l = g_lamps[i];
        ground[i] = lamp_ground(l);
        Vec3 d = geo::to_ecef(l.lat, l.lon, 0) - anchor;
        auto& t = bins[{(int)std::floor(d.dot(e0) / kChunkM), (int)std::floor(d.dot(n0) / kChunkM)}];
        t.sum_lat += l.lat; t.sum_lon += l.lon; t.sum_h += ground[i] + l.head_m;
        t.idx.push_back(i);
    }
    size_t bytes = 0;
    auto fsize = [](const std::string& p) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        return GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &a) ? (size_t)a.nFileSizeLow : (size_t)0;
    };
    for (auto& [k, t] : bins) {
        if (!ok) break;
        Chunk c;
        c.lamps = t.idx.size();
        c.lat = t.sum_lat / c.lamps;
        c.lon = t.sum_lon / c.lamps;
        c.h = t.sum_h / c.lamps;
        Vec3 e, n, u;
        geo::enu_axes(c.lat, c.lon, e, n, u);
        Vec3 O = geo::to_ecef(c.lat, c.lon, c.h);
        std::vector<spike::SrcLamp> src;
        src.reserve(c.lamps);
        for (uint32_t i : t.idx) {
            const auto& l = g_lamps[i];
            Vec3 d = geo::to_ecef(l.lat, l.lon, ground[i] + l.head_m) - O;
            src.push_back({(float)d.dot(e), (float)d.dot(u), (float)-d.dot(n), l.color, l.level, kKindCd[l.kind % 3] * spike::kLevel[l.level & 3]});
        }
        auto levels = spike::build_lod_levels(src, kBands);
        for (int b = 0; b < kNumBands && ok; ++b) {
            c.lights[b] = (uint32_t)levels[b].lights.size();
            g_band_total[b] += levels[b].lights.size();
            char name[64];
            std::snprintf(name, sizeof name, "c%+04d%+04d_L%d.obj", k.first, k.second, b);
            c.file[K_LIGHTS][b] = name;
            std::vector<spike::LodLevel> one = {{0, 200000, levels[b].lights}};
            ok = spike::write_lod_lights_obj(gen + name, one);
            bytes += fsize(gen + name);
            if (b >= kSplit && ok) {
                std::snprintf(name, sizeof name, "c%+04d%+04d_C%d.obj", k.first, k.second, b);
                c.file[K_CARPET][b] = name;
                ok = spike::write_carpet_obj(gen + name, levels[b].lights, carpet_radius(b), kGainDataref);
                bytes += fsize(gen + name);
            }
        }
        g_chunks.push_back(std::move(c));
    }
    g_gen_ms = (qpc_us() - t0) / 1000.0;
    g_gen_mb = bytes / 1048576.0;
    g_stage = ok ? 4 : -1;
}

// ---- loading ------------------------------------------------------------------------------------
void loaded_cb(XPLMObjectRef obj, void* ref) {
    size_t r = (size_t)(uintptr_t)ref;
    size_t ci = r >> 8;
    int k = (int)((r >> 4) & 15), b = (int)(r & 15);
    --g_loads_pending;
    Chunk& c = g_chunks[ci];
    c.loading[k][b] = false;
    if (!obj) ++g_loads_failed;
    else if (g_stage != 5 && g_stage != 41) XPLMUnloadObject(obj);  // shutting down
    else { c.obj[k][b] = obj; ++g_loads_done; }
}

void start_load(size_t ci, int k, int b) {
    Chunk& c = g_chunks[ci];
    std::string p = g_rel_dir + c.file[k][b];
    c.loading[k][b] = true;
    ++g_loads_pending;
    XPLMLoadObjectAsync(p.c_str(), loaded_cb, (void*)(uintptr_t)((ci << 8) | ((size_t)k << 4) | (size_t)b));
}

bool pump_initial_loads() {
    while (g_loads_pending < kMaxInFlight && g_initial_next < g_initial_loads.size()) {
        const LoadJob& j = g_initial_loads[g_initial_next++];
        start_load(j.chunk, j.kind, j.band);
    }
    return g_initial_next >= g_initial_loads.size() && g_loads_pending == 0;
}

// ---- poses --------------------------------------------------------------------------------------
XPLMDrawInfoDouble_t chunk_pose(const Chunk& c) {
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
    Vec3 ax[3] = {e, u, n * -1.0};
    geo::Mat3 R;
    for (int k = 0; k < 3; ++k) {
        Vec3 d = (w2l(O + ax[k] * s) - w2l(O - ax[k] * s)) * (1.0 / (2 * s));
        R.m[k][0] = d.x; R.m[k][1] = d.y; R.m[k][2] = d.z;
    }
    orient::HPR hpr = orient::decompose(R);
    XPLMDrawInfoDouble_t di;
    di.structSize = sizeof di;
    di.x = x; di.y = y; di.z = z;
    di.heading = hpr.heading_deg;
    di.pitch = hpr.pitch_deg;
    di.roll = hpr.roll_deg;
    return di;
}

// X-Plane moves its local origin now and then; cached local positions and poses are then stale.
void check_origin() {
    double x, y, z;
    XPLMWorldToLocal(kCenterLat, kCenterLon, 0, &x, &y, &z);
    if (std::isnan(g_ref_x) || std::fabs(x - g_ref_x) > 0.5 || std::fabs(y - g_ref_y) > 0.5 || std::fabs(z - g_ref_z) > 0.5) {
        if (!std::isnan(g_ref_x)) ++g_origin_shifts;
        g_ref_x = x; g_ref_y = y; g_ref_z = z;
        for (auto& c : g_chunks) c.pos_ok = c.pose_ok = false;
    }
}

float carpet_gain_now() {
    float on = dr_lights_on ? std::clamp(XPLMGetDataf(dr_lights_on), 0.0f, 1.0f) : 1.0f;
    return g_user_gain * on;
}

void place_instance(Chunk& c, int kind, XPLMObjectRef obj) {
    if (!c.pose_ok) { c.pose = chunk_pose(c); c.pose_ok = true; }
    const char* no_drefs[] = {nullptr};
    const char* carpet_drefs[] = {kGainDataref, nullptr};
    c.inst = XPLMCreateInstance(obj, kind == K_CARPET ? carpet_drefs : no_drefs);
    XPLMInstanceSetAutoShift(c.inst);
    float gain = g_gain_sent < 0 ? carpet_gain_now() : g_gain_sent;
    XPLMInstanceSetPositionDouble(c.inst, &c.pose, kind == K_CARPET ? &gain : nullptr);
}

// Hand a changed carpet brightness to every carpet instance (only when it moved by >1 %).
void push_gain() {
    float g = carpet_gain_now();
    if (g_gain_sent >= 0 && std::fabs(g - g_gain_sent) <= 0.01f * std::max(g_gain_sent, 0.01f)) return;
    g_gain_sent = g;
    for (auto& c : g_chunks)
        if (c.inst && c.cur_kind == K_CARPET) {
            if (!c.pose_ok) { c.pose = chunk_pose(c); c.pose_ok = true; }
            XPLMInstanceSetPositionDouble(c.inst, &c.pose, &g);
        }
}

void clear_instances() {
    for (auto& c : g_chunks) {
        if (c.inst) { XPLMDestroyInstance(c.inst); c.inst = nullptr; }
        c.cur_band = c.cur_kind = -1;
    }
}

int wanted_band(const Chunk& c, double d) {
    for (int b = 0; b < kNumBands; ++b) {
        double edge = kBands[b].far_m;
        if (c.want >= 0) edge *= (b < c.want) ? (1 - kHyst) : (1 + kHyst);
        if (d < edge) return b;
    }
    return -1;
}

// Per frame while lamps are on: distance + wanted band per chunk, loads and swaps only where something
// changed, a small round-robin unload check. No allocations.
void update_lamps(bool unlimited) {
    if (g_mode < 0 || g_stage != 5) return;
    double t0 = qpc_us();
    check_origin();
    double cx = XPLMGetDataf(dr_vx), cy = XPLMGetDataf(dr_vy), cz = XPLMGetDataf(dr_vz);
    const int m = g_mode;
    g_changes.clear();
    for (size_t ci = 0; ci < g_chunks.size(); ++ci) {
        Chunk& c = g_chunks[ci];
        if (!c.pos_ok) { XPLMWorldToLocal(c.lat, c.lon, c.h, &c.lx, &c.ly, &c.lz); c.pos_ok = true; }
        double dx = c.lx - cx, dy = c.ly - cy, dz = c.lz - cz;
        c.dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        double d = std::max(0.0, c.dist - kSlackM);
        int w = wanted_band(c, d);
        c.want = w;
        int tb = -1, tk = -1;
        if (w >= 0) {
            int kw = kind_of(m, w);
            if (!c.obj[kw][w] && !c.loading[kw][w] && g_loads_pending < kMaxInFlight) start_load(ci, kw, w);
            if (w > 0 && d < kBands[w - 1].far_m * 1.2) {  // prefetch the next finer band
                int kp = kind_of(m, w - 1);
                if (!c.obj[kp][w - 1] && !c.loading[kp][w - 1] && g_loads_pending < kMaxInFlight - 2) start_load(ci, kp, w - 1);
            }
            for (int b = w; b < kNumBands && tb < 0; ++b) if (c.obj[kind_of(m, b)][b]) tb = b;
            for (int b = w - 1; b >= 0 && tb < 0; --b) if (c.obj[kind_of(m, b)][b]) tb = b;
            if (tb >= 0) tk = kind_of(m, tb);
        }
        c.tgt_band = tb;
        c.tgt_kind = tk;
        if (tb != c.cur_band || tk != c.cur_kind) g_changes.push_back({c.dist, ci});
    }
    // unload finer bands of chunks well past them (8 chunks per frame, round robin)
    for (int n = 0; n < 8 && !g_chunks.empty(); ++n) {
        Chunk& c = g_chunks[g_unload_cursor++ % g_chunks.size()];
        double d = std::max(0.0, c.dist - kSlackM);
        for (int k = 0; k < 2; ++k)
            for (int b = 0; b < kNumBands - 1; ++b)
                if (c.obj[k][b] && !(b == c.cur_band && k == c.cur_kind) && b < c.want - 1 && d > kBands[b].far_m * 1.6) {
                    XPLMUnloadObject(c.obj[k][b]);
                    c.obj[k][b] = nullptr;
                    ++g_unloads_done;
                }
    }
    if (g_changes.size() > 1) std::sort(g_changes.begin(), g_changes.end());
    for (auto& [dd, ci] : g_changes) {
        if (!unlimited && qpc_us() - t0 > kSwapBudgetUs) break;
        Chunk& c = g_chunks[ci];
        if (c.inst) { XPLMDestroyInstance(c.inst); c.inst = nullptr; }
        c.cur_band = c.tgt_band;
        c.cur_kind = c.tgt_kind;
        if (c.cur_band >= 0) place_instance(c, c.cur_kind, c.obj[c.cur_kind][c.cur_band]);
        ++g_swaps;
    }
    push_gain();
}

// lights: X-Plane lights held; dots: carpet dots held
size_t held(size_t* dots = nullptr, size_t* per_band = nullptr) {
    size_t n = 0, d = 0;
    for (auto& c : g_chunks) {
        if (!c.inst || c.cur_band < 0) continue;
        if (c.cur_kind == K_CARPET) d += c.lights[c.cur_band];
        else n += c.lights[c.cur_band];
        if (per_band) per_band[c.cur_band] += c.lights[c.cur_band];
    }
    if (dots) *dots = d;
    return n;
}

void set_mode(int m) {
    if (m >= 0 && g_stage != 5) {
        log("roads: lamps not ready yet (stage %d) - stays off", g_stage.load());
        m = MODE_OFF;
    }
    double t0 = qpc_us();
    clear_instances();
    g_mode = m;
    g_gain_sent = -1.0f;
    update_lamps(true);
    for (int i = 0; i < 3; ++i) XPLMCheckMenuItem(g_menu, g_mi_mode[i], i == m + 1 ? xplm_Menu_Checked : xplm_Menu_Unchecked);
    size_t dots = 0, lights = held(&dots);
    log("roads: lamps %s, switch took %.1f ms, %zu X-Plane lights + %zu carpet dots held", mode_name(m), (qpc_us() - t0) / 1000.0, lights, dots);
}

void dump_csv() {
    std::string path = g_dir + "roads_bench.csv";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fputs("mode,frames,main_cpu_ms_avg,main_cpu_ms_p50,main_cpu_ms_p95,frame_ms_avg,frame_ms_p95,gpu_ms_avg,plugin_us_avg,plugin_us_max,xp_lights_held,carpet_dots\n", f);
    for (auto& r : g_csv) { std::fputs(r.c_str(), f); std::fputc('\n', f); }
    std::fclose(f);
    log("roads: wrote %s", path.c_str());
}

void bench_frame(const Sample& s, double now) {
    double t = (now - g_bench.t0) / 1e6;
    int mode = kBenchModes[g_bench.step];
    if (t > 4.0 && s.frame_ms > 0) g_bench.acc.push_back(s);
    if (t <= 12.0) return;
    int slot = mode + 1;
    size_t dots = 0, lights = held(&dots);
    std::string row = summarize(mode_name(mode), g_bench.acc);
    char extra[60];
    std::snprintf(extra, sizeof extra, ",%zu,%zu", lights, dots);
    row += extra;
    g_csv.push_back(row);
    log("roads: BENCH round %d %s", g_bench.step / kSlots + 1, row.c_str());
    std::vector<float> cpu, pl, gp;
    for (auto& x : g_bench.acc) { cpu.push_back(x.main_cpu_ms); pl.push_back(x.plugin_us); gp.push_back(x.gpu_ms); }
    g_bench.p50[slot].push_back(pctl(cpu, 0.5));
    g_bench.p95[slot].push_back(pctl(cpu, 0.95));
    g_bench.plug[slot].push_back(pctl(pl, 0.5));
    g_bench.gpu[slot].push_back(pctl(gp, 0.5));
    g_bench.held[slot].push_back((float)lights);
    g_bench.acc.clear();
    if (++g_bench.step < kBenchSteps) {
        set_mode(kBenchModes[g_bench.step]);
        g_bench.t0 = qpc_us();
        return;
    }
    g_bench.running = false;
    set_mode(MODE_H);
    float off50 = pctl(g_bench.p50[0], 0.5), off95 = pctl(g_bench.p95[0], 0.5), offg = pctl(g_bench.gpu[0], 0.5);
    for (int m = 0; m < 2; ++m) {
        float d50 = pctl(g_bench.p50[m + 1], 0.5) - off50, d95 = pctl(g_bench.p95[m + 1], 0.5) - off95, dg = pctl(g_bench.gpu[m + 1], 0.5) - offg;
        char buf[300];
        std::snprintf(buf, sizeof buf, "SUMMARY,%s,delta_p50=%+.2f ms,delta_p95=%+.2f ms,delta_gpu_p50=%+.2f ms,xp_lights_held=%.0f,plugin_us_p50=%.1f", kModeName[m], d50,
                      d95, dg, pctl(g_bench.held[m + 1], 0.5), pctl(g_bench.plug[m + 1], 0.5));
        g_csv.push_back(buf);
        log("roads: %s", buf);
    }
    dump_csv();
}

// ---- per frame ----------------------------------------------------------------------------------
float loop_cb(float, float, int, void*) {
    double t_start = qpc_us();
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

    int st = g_stage.load();
    if (st == 2 && g_worker.joinable()) {
        g_worker.join();
        log("roads: read the road networks in %.0f ms on a worker thread:", g_read_ms);
        for (auto& l : g_report) log("roads:   %s", l.c_str());
        log("roads: %zu road chains (%zu with lamp rules), %.0f km of road, %zu lamps within %.0f km (%.1f per road km). Probing %zu terrain points...",
            g_place.chains, g_place.chains_with_rules, g_place.road_km, g_lamps.size(), kRadiusM / 1000, g_place.road_km > 0 ? g_lamps.size() / g_place.road_km : 0.0,
            g_lat_keys.size());
    }
    if (st == 2 && probe_some(2000.0)) {
        log("roads: terrain probed (%zu points, %zu misses, %.0f ms main thread in 2 ms slices). Building objects...", g_lat_keys.size(), g_probe_miss, g_probe_ms);
        g_stage = 3;
        g_worker = std::thread(generate_worker);
    }
    if ((st == 4 || st == -1) && g_worker.joinable()) {
        g_worker.join();
        if (st == -1) log("roads: object generation FAILED - lamps stay off");
        else {
            std::string line;
            for (int b = 0; b < kNumBands; ++b) {
                char buf[80];
                std::snprintf(buf, sizeof buf, " %.1f-%.0f km: %zu%s,", kBands[b].near_m / 1000, kBands[b].far_m / 1000, g_band_total[b],
                              b >= kSplit ? " (carpet in H)" : "");
                line += buf;
            }
            log("roads: objects written in %.0f ms (%.1f MB), %zu chunks of 2 km. Lights per band:%s", g_gen_ms, g_gen_mb, g_chunks.size(), line.c_str());
            g_rel_dir = "Resources/plugins/LumenGridSpike/generated/";
            for (size_t i = 0; i < g_chunks.size(); ++i)  // only the coarsest band of each kind up front
                for (int k = 0; k < 2; ++k) g_initial_loads.push_back({i, k, kNumBands - 1});
            g_load_t0 = qpc_us();
            g_stage = 41;
        }
    }
    if (g_stage == 41 && pump_initial_loads()) {
        g_stage = 5;
        log("roads: %zu objects loaded in %.1f s (%d failed); worst frame while loading %.1f ms, worst time in this plugin's frame code %.2f ms. Ready - lamps ON (H).",
            g_initial_loads.size(), (qpc_us() - g_load_t0) / 1e6, g_loads_failed, g_load_worst_frame, g_load_worst_ours_us / 1000.0);
        set_mode(MODE_H);
    }
    if (g_stage == 5) update_lamps(false);

    s.plugin_us = (float)(qpc_us() - t_start);
    if (g_stage == 41) {
        g_load_worst_frame = std::max(g_load_worst_frame, s.frame_ms);
        g_load_worst_ours_us = std::max(g_load_worst_ours_us, s.plugin_us);
    }
    if (g_bench.running) bench_frame(s, t_start);
    if (s.frame_ms > 0) g_win.push_back(s);
    static double last_log = qpc_us();
    if (qpc_us() - last_log > 5e6 && !g_win.empty()) {
        last_log = qpc_us();
        size_t pb[kNumBands] = {}, dots = 0;
        size_t lights = held(&dots, pb);
        char bands[200] = "";
        for (int b = 0, n = 0; b < kNumBands; ++b) n += std::snprintf(bands + n, sizeof bands - n, "%s%zu", b ? "/" : "", pb[b]);
        log("roads: [%s] %s | %zu X-Plane lights + %zu carpet dots (per band %s), carpet gain %.3f (%.2fx physical), loads %zu, unloads %zu, swaps %zu",
            mode_name(g_mode), summarize("5s", g_win).c_str(), lights, dots, bands, g_gain_sent, g_user_gain / spike::kCarpetPhysicalGain, g_loads_done,
            g_unloads_done, g_swaps);
        g_win.clear();
    }
    return -1.0f;
}

// ---- menu ---------------------------------------------------------------------------------------
enum { M_OFF = 1, M_G, M_H, M_BRIGHTER, M_DIMMER, M_PHYSICAL, M_BENCH, M_G500, M_G2000, M_G5000, M_G11000 };

void goto_view(double alt_m) {
    // 12 km south-west of the centre (over Inglewood/KLAX), facing north-east towards downtown.
    XPLMPlaceUserAtLocation(kCenterLat - 0.08, kCenterLon - 0.10, (float)alt_m, 40.0f, 0.0f);
    XPLMSetDataf(dr_zulu, 6 * 3600.0f);  // 22:00 PST
    log("roads: placed user at %.0f m south-west of the city, facing downtown, 22:00 local", alt_m);
}

void set_user_gain(float g) {
    g_user_gain = std::clamp(g, 0.01f, 1.0f);  // 1.0 = 16x physical (the object's headroom)
    push_gain();
    log("roads: far carpet brightness %.2fx physical", g_user_gain / spike::kCarpetPhysicalGain);
}

void menu_cb(void*, void* item) {
    switch ((intptr_t)item) {
        case M_OFF: g_bench.running = false; set_mode(MODE_OFF); break;
        case M_G: g_bench.running = false; set_mode(MODE_G); break;
        case M_H: g_bench.running = false; set_mode(MODE_H); break;
        case M_BRIGHTER: set_user_gain(g_user_gain * 1.4142f); break;
        case M_DIMMER: set_user_gain(g_user_gain / 1.4142f); break;
        case M_PHYSICAL: set_user_gain(4.0f * spike::kCarpetPhysicalGain); break;
        case M_BENCH:
            if (g_stage != 5) { log("roads: benchmark needs the lamps ready (stage %d)", g_stage.load()); break; }
            g_bench = Bench{};
            g_bench.running = true;
            g_bench.t0 = qpc_us();
            set_mode(kBenchModes[0]);
            log("roads: benchmark started: 3 rounds of OFF, G, H - 12 s each. Hands off for 2 minutes.");
            break;
        case M_G500: goto_view(500); break;
        case M_G2000: goto_view(2000); break;
        case M_G5000: goto_view(5000); break;
        case M_G11000: goto_view(11000); break;
    }
}

}  // namespace

PLUGIN_API int XPluginStart(char* name, char* sig, char* desc) {
    std::strcpy(name, "LumenGrid Spike");
    std::strcpy(sig, "claude.lumengrid.spike");
    std::strcpy(desc, "LumenGrid checkpoint-3 test: street lamps on the real roads around Los Angeles. Built and optimized by Claude.");
    XPLMEnableFeature("XPLM_USE_NATIVE_PATHS", 1);
    log_banner("LumenGrid Spike (real roads, LA, hybrid v2: near lights + far carpet)", "0.11.0");

    char path[512];
    XPLMGetPluginInfo(XPLMGetMyID(), nullptr, path, nullptr, nullptr);
    g_dir = path;
    for (int i = 0; i < 2; ++i) g_dir = g_dir.substr(0, g_dir.find_last_of("\\/"));
    g_dir += "\\";
    char sys[512];
    XPLMGetSystemPath(sys);
    g_xp_root = sys;

    dr_zulu = XPLMFindDataRef("sim/time/zulu_time_sec");
    dr_gpu = XPLMFindDataRef("sim/time/gpu_time_per_frame_sec_approx");
    dr_vx = XPLMFindDataRef("sim/graphics/view/view_x");
    dr_vy = XPLMFindDataRef("sim/graphics/view/view_y");
    dr_vz = XPLMFindDataRef("sim/graphics/view/view_z");
    dr_lights_on = XPLMFindDataRef("sim/graphics/scenery/percent_lights_on");
    if (!dr_zulu || !dr_gpu || !dr_vx || !dr_vy || !dr_vz) {
        log("roads: required dataref missing, not starting");
        return 0;
    }
    // Must exist before any carpet object loads, even though instances pass their own value.
    g_gain_ref = XPLMRegisterDataAccessor(kGainDataref, xplmType_Float, 0, nullptr, nullptr,
                                          [](void*) -> float { return g_gain_sent < 0 ? 0.0f : g_gain_sent; }, nullptr, nullptr, nullptr, nullptr, nullptr,
                                          nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!dr_lights_on) log("roads: sim/graphics/scenery/percent_lights_on not found - far carpet stays on day and night");
    g_changes.reserve(4096);

    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    std::thread([] {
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
    g_mi_mode[1] = XPLMAppendMenuItem(g_menu, "Lamps: G (all X-Plane lights, last version)", (void*)M_G, 0);
    g_mi_mode[2] = XPLMAppendMenuItem(g_menu, "Lamps: H (hybrid: near lights + far glow)", (void*)M_H, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Far glow: brighter", (void*)M_BRIGHTER, 0);
    XPLMAppendMenuItem(g_menu, "Far glow: dimmer", (void*)M_DIMMER, 0);
    XPLMAppendMenuItem(g_menu, "Far glow: reset", (void*)M_PHYSICAL, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Run benchmark (2 min, hands off)", (void*)M_BENCH, 0);
    XPLMCheckMenuItem(g_menu, g_mi_mode[0], xplm_Menu_Checked);

    g_stage = 1;
    g_worker = std::thread(read_roads_worker);
    log("roads: reading the road networks X-Plane draws within %.0f km of %.2f, %.2f (worker thread)...", kRadiusM / 1000, kCenterLat, kCenterLon);

    XPLMCreateFlightLoop_t fl{sizeof(XPLMCreateFlightLoop_t), xplm_FlightLoop_Phase_BeforeFlightModel, loop_cb, nullptr};
    g_loop = XPLMCreateFlightLoop(&fl);
    XPLMScheduleFlightLoop(g_loop, -1.0f, 1);
    return 1;
}

PLUGIN_API void XPluginStop() {
    clear_instances();
    g_stage = 0;  // late load callbacks unload their object
    if (g_worker.joinable()) g_worker.join();
    if (!g_csv.empty()) dump_csv();
    for (auto& c : g_chunks)
        for (auto& row : c.obj)
            for (auto& o : row)
                if (o) { XPLMUnloadObject(o); o = nullptr; }
    if (g_loop) XPLMDestroyFlightLoop(g_loop);
    if (g_gain_ref) XPLMUnregisterDataAccessor(g_gain_ref);
    if (g_probe) XPLMDestroyProbe(g_probe);
    if (g_menu) XPLMDestroyMenu(g_menu);
    if (g_main_thread) CloseHandle(g_main_thread);
}

PLUGIN_API int XPluginEnable() { return 1; }
PLUGIN_API void XPluginDisable() {
    clear_instances();
    g_mode = MODE_OFF;
}
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int, void*) {}
