// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// LumenGrid streaming test: street lamps on the real roads X-Plane draws, everywhere around the camera
// out to the horizon, like an open-world game streams a city:
//   - 1x1 degree tiles within the horizon radius are read nearest first on low-priority worker threads
//     (scenery_packs.ini + library.txt + DSF road networks + .net lamp rules -> lamps; ground height from
//     terrain probes near the aircraft, from the base-mesh DSF's terrain vertices further out);
//   - each tile is a four-level hierarchy, like a game's LOD tree: the whole tile as one object far away,
//     1/8 degree blocks at middle distance, 2 km chunks, then ~500 m near cells whose objects start at
//     X-Plane's own lamp LOD distance (X-Plane's lamps, with their road light, cover the closest ring). Every level has distance bands whose
//     merge cell grows with distance (mode G, the look the user chose);
//   - band objects are written and loaded on demand, nearest first; a level switches only when every
//     piece it switches to is loaded, so nothing goes dark while streaming;
//   - X-Plane itself skips whatever is off screen, so turning the camera never pops anything;
//   - tiles well past the horizon are unloaded and their files deleted.
// Built and optimized by Claude. All code original.

#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMInstance.h>
#include <XPLMMenus.h>
#include <XPLMPlanes.h>
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMScenery.h>
#include <XPLMUtilities.h>
#include <XPStandardWidgets.h>
#include <XPWidgets.h>

#include "common/geo.h"
#include "common/log.h"
#include "common/xp_orient.h"
#include "lamps/placer.h"
#include "scenery/scenery.h"
#include "spike/lamp_obj.h"

#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace lg;
using geo::Vec3;

namespace {

// ---- configuration ------------------------------------------------------------------------------
// Residential / arterial / highway (cd). Arterials and highways carry about 2x and 3x the lamp power of side
// streets (150-250 W vs 70-100 W HPS equivalents), which is why they read as bright lines from the air.
// 1.1.0: 35 % lower than 1.0.0 (users and real night photos: cities read as points with dark gaps, not a glowing
// sheet). The night switch-off threshold in lamp_obj.cpp (only side streets go dark) is scaled to match.
// Then far traffic: one point stands for a few cars (headlights seen from above and the side, tail lights much
// dimmer), and roadside commercial floodlights (car parks, petrol stations, shops) brighter than a street lamp.
// Tuned against ~20 aerial night photos (LA, European cities): side streets read as a dim, sparse fill between
// clearly brighter arterial/highway lines (low-wattage LED with downward optics), and car parks/stadiums stand
// out as the brightest patches. Ratio side street : arterial : highway about 1 : 2.6 : 3.8.
// House/window light is dim and warm; motorway high masts (25 m, several floodlights each) are the brightest.
// Extras are sparse (to keep the light count low), so each point stands for more cars/windows/floodlights.
constexpr float kKindCd[lamps::kNumKinds] = {7500.0f, 19500.0f, 28300.0f, 4500.0f, 1800.0f, 24000.0f, 3500.0f, 45000.0f};
constexpr int kNumBands = 10;
// near, far, merge cell (0 = every lamp). Bands 0-6 are mode G's; 7-9 extend it to the horizon.
const spike::LodSpec kBands[kNumBands] = {{0, 2500, 0},        {2500, 4000, 20},      {4000, 6500, 32},     {6500, 10000, 50},
                                          {10000, 16000, 80},   {16000, 25000, 125},   {25000, 40000, 200},  {40000, 120000, 320},
                                          {120000, 250000, 700}, {250000, 600000, 1500}};
// Adaptive split tree (like a game's terrain quadtree): each tile is the root; a node splits into its four
// quarters whenever the camera is nearer than kSplitK times the node's size, down to kTreeDepth (~430 m).
// So every piece has the size its distance needs: ~400 m pieces under the aircraft, ~5 km at 20 km,
// ~75 km near the horizon. A node's band is chosen from its nearest point; with this rule its far side is
// at most ~1.35x further, so it is never drawn with much more detail than can be seen.
constexpr int kTreeDepth = 8;      // 1 degree / 2^8: ~430 m leaves
constexpr int kNumLevels = kTreeDepth + 1;
constexpr double kSplitK = 4.0;
// What a node keeps in RAM: lights pre-merged at 1/40 of its size (finer than any band it will use: it is
// shown from ~4x its size, where the band cell is ~1/125 of the distance = ~1/33 of its size); leaves keep every lamp.
inline float premerge_for(int depth, double size_m) { return depth == kTreeDepth ? 0.0f : (float)(size_m / 40.0); }
// X-Plane draws its own street-lamp objects (with their road light pools and glow) out to ATTR_LOD 750 m,
// stretched by its LOD settings. Our near objects start at the same ATTR_LOD distance, so X-Plane applies the
// same stretch to both: its lamps up close, ours from where they fade.
constexpr float kXpLampLodM = 750.0f;
constexpr double kHyst = 0.06;
constexpr double kProbeM = 60000.0;                // tiles this close are measured with terrain probes
constexpr double kMinRadiusM = 50000.0, kMaxRadiusM = 650000.0;
constexpr int kElevN = 256;                        // DSF terrain grid per tile (~400 m)
constexpr int kMaxInFlight = 6;
// Dusk switch-on: photocells turn lamps on one by one around sunset. Published value = share of switch-on
// groups that are on (0, 1/4, ..., 1); objects hide group k while it is <= (k + 0.5) / 4.
constexpr const char* kDuskDataref = "lumengrid/dusk";
constexpr const char* kNightDataref = "lumengrid/night";      // 1 during late-night hours (switch-off, dimming)
constexpr const char* kFlickerDataref = "lumengrid/flicker";  // 0..1 sawtooth driving failing lamps
constexpr double kNightStartH = 0.5, kNightEndH = 5.0;              // local time
constexpr double kFlickerCycleS = 40.0;
std::atomic<float> g_cd_scale{1.0f};  // light size option, read by the workers when writing light files
constexpr double kDuskStartDeg = 1.5, kDuskFullDeg = -3.0;  // sun elevation: first lamps on, all on

// ---- small helpers ------------------------------------------------------------------------------
double qpc_us() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}
inline uint64_t key2(int i, int j) { return ((uint64_t)(uint32_t)(i + (1 << 20)) << 32) | (uint32_t)(j + (1 << 20)); }
// Horizontal metres between two lat/lon points (equirectangular at their mean latitude: fine below ~500 km).
double ground_dist(double la1, double lo1, double la2, double lo2) {
    double dx = (lo2 - lo1) * 111320.0 * std::cos(0.5 * (la1 + la2) * geo::kDeg), dy = (la2 - la1) * 110574.0;
    return std::sqrt(dx * dx + dy * dy);
}

// ---- tiles and cells ----------------------------------------------------------------------------
using Lights = std::vector<spike::LodLight>;

struct CellBuild {
    int level, parent;  // level = tree depth (0 = tile); parent: index into TileWork::cells, -1 for the tile
    double lat, lon, h, radius, size_m;
    std::string name;
    std::shared_ptr<const Lights> src;
};

// Everything a tile needs while it is being built; handed between worker and main thread, one at a time.
struct TileWork {
    int lat = 0, lon = 0;
    std::vector<lamps::RoadLamp> lamps;
    scen::ElevGrid elev;
    std::vector<std::string> report;
    lamps::PlaceStats st;
    double read_ms = 0, build_ms = 0;
    bool probe = false;
    lamps::PlaceOptions opt;  // which lights to place (menu), fixed when the tile is read
    double lat0 = 0, lon0 = 0, dlat = 0, dlon = 0;  // probe lattice
    std::vector<std::pair<int, int>> keys;
    std::unordered_map<uint64_t, uint32_t> index;
    std::vector<float> lat_h;
    size_t probed = 0, probe_miss = 0;
    std::vector<CellBuild> cells;
    // Main-thread setup of the built tile, a slice per frame: cells made so far and the tree links.
    size_t setup_i = 0;
    std::vector<int> cell_of;
    std::vector<std::vector<int>> kids;
};

struct Cell {
    bool alive = false;
    uint32_t gen = 0;
    int level = 0;  // tree depth
    double lat = 0, lon = 0, h = 0, radius = 0, size_m = 0;
    float premerge = 0;
    std::string path;  // without "_<band>.obj"
    std::shared_ptr<const Lights> src;
    uint8_t fstate[kNumBands] = {};  // 0 none, 1 queued, 2 written, 3 failed
    uint32_t lights[kNumBands] = {};
    bool flick[kNumBands] = {};
    XPLMObjectRef obj[kNumBands] = {};
    bool loading[kNumBands] = {};
    int want = -1, cur = -1, tgt = -1;
    XPLMInstanceRef inst = nullptr;
    bool pos_ok = false, pose_ok = false;
    double lx = 0, ly = 0, lz = 0, near_m = 1e12;
    XPLMDrawInfoDouble_t pose{};
    uint32_t stamp = 0;  // last frame it was within reach (unloading)
    uint32_t ver_all = 0, ver_flick = 0;  // which dusk/night and flicker values its instance has been given
    uint16_t wg[kNumBands] = {};          // light-file generation of each band's file (brightness changes)
    bool stale[kNumBands] = {};           // loaded object is from an older generation: shown until the new one is in
};
std::vector<Cell> g_cells;
std::vector<int> g_free_cells;

enum TileState { T_QUEUED, T_READING, T_PROBE, T_BUILDING, T_SETUP, T_READY, T_EMPTY };
struct Node { int cell = -1; bool sub = false, kids_live = false; std::vector<Node> kids; };  // kids_live: a child may still show something
struct Tile {
    int lat = 0, lon = 0;
    uint32_t gen = 0;
    int state = T_QUEUED;
    double near_m = 0;
    std::shared_ptr<TileWork> work;
    Node root;
    size_t lamps = 0, cells = 0;
    std::string dir;
};
std::map<std::pair<int, int>, Tile> g_tiles;
uint32_t g_tile_gen = 0;

// ---- worker threads -----------------------------------------------------------------------------
enum JobType { J_READ, J_BUILD, J_WRITE, J_DELETE_DIR };
struct Job {
    JobType type;
    double prio = 0;  // smaller first
    int lat = 0, lon = 0;
    uint32_t gen = 0;  // tile gen (READ/BUILD) or cell gen (WRITE)
    std::shared_ptr<TileWork> work;
    int cell = -1, band = -1;
    std::shared_ptr<const Lights> src;
    float cell_m = 0, lod_near = 0;
    lamps::NightPolicy night{};
    std::string path;
    uint16_t wgen = 0;  // WRITE: light-file generation
    // results
    bool ok = false;
    uint32_t count = 0, flick = 0;
};
std::mutex g_mx;
std::condition_variable g_cv;
std::vector<Job> g_jobs;       // pending
std::vector<Job> g_done;       // finished, for the main thread
bool g_quit = false;
std::vector<std::thread> g_workers;
std::atomic<int> g_jobs_running{0};

// Scenery context, owned by worker 0 (the only one that reads scenery).
std::vector<std::string> g_packs;
scen::Library g_lib;
std::vector<std::pair<std::string, std::shared_ptr<scen::NetDef>>> g_net_cache;
std::string g_xp_root, g_dir, g_gen_dir, g_rel_gen;
std::atomic<bool> g_scenery_ready{false};
std::string g_pack_note;
std::mutex g_head_mx;
std::unordered_map<std::string, lamps::LampHead> g_head_cache;  // model file -> light position

void push_job(Job j) {
    std::lock_guard<std::mutex> lk(g_mx);
    g_jobs.push_back(std::move(j));
    g_cv.notify_all();
}

void job_read(Job& j) {
    TileWork& w = *j.work;
    double t0 = qpc_us();
    scen::TileReport rep;
    auto nets = scen::gather_tile_networks(w.lat, w.lon, g_packs, g_lib, g_net_cache, rep);
    auto keep = [&](double la, double lo) { return la >= w.lat && la < w.lat + 1 && lo >= w.lon && lo < w.lon + 1; };
    // Light position of each lamp rule's model (and its OBJECT_ALT alternatives, averaged), as X-Plane resolves
    // it here: so our lamps sit on X-Plane's lamp heads, not at the pole foot.
    std::unordered_map<const scen::LampRule*, lamps::LampHead> heads;
    auto head_of = [&](const scen::LampRule& r) {
        auto it = heads.find(&r);
        if (it != heads.end()) return it->second;
        lamps::LampHead sum;
        int n = 0;
        auto add = [&](const std::string& vpath) {
            std::string file = g_lib.resolve(vpath, w.lat + 0.5, w.lon + 0.5);
            if (file.empty()) return;
            lamps::LampHead h;
            {
                std::lock_guard<std::mutex> lk(g_head_mx);
                auto c = g_head_cache.find(file);
                if (c != g_head_cache.end()) h = c->second;
                else {
                    h = g_head_cache[file] = lamps::read_lamp_head(file);
                    if (h.ok) log("stream: lamp model %s: light %.2f m up, %.2f m out on the arm", vpath.c_str(), h.y, -h.z);
                    else log("stream: lamp model %s: no light found, using a typical height", vpath.c_str());
                }
            }
            if (!h.ok) return;
            sum.x += h.x; sum.y += h.y; sum.z += h.z;
            ++n;
        };
        add(r.obj);
        for (auto& a : r.alts) add(a);
        if (n) { sum.x /= n; sum.y /= n; sum.z /= n; sum.ok = true; }
        return heads[&r] = sum;
    };
    for (auto& n : nets) lamps::place_lamps(n, keep, w.lamps, w.st, head_of, w.opt);
    w.report = std::move(rep.lines);
    if (!w.lamps.empty()) {
        std::string base = scen::base_mesh_path(w.lat, w.lon, g_packs), err;
        if (!base.empty()) scen::read_dsf_elevation_file(base, w.lat, w.lon, kElevN, w.elev, err);
        if (w.probe) {  // lattice corners for terrain probes on the main thread
            const double kx = 111320.0 * std::cos((w.lat + 0.5) * geo::kDeg), ky = 110574.0;
            w.lat0 = w.lat;
            w.lon0 = w.lon;
            w.dlat = 250.0 / ky;
            w.dlon = 250.0 / kx;
            for (auto& l : w.lamps) {
                int i = (int)std::floor((l.lat - w.lat0) / w.dlat), jj = (int)std::floor((l.lon - w.lon0) / w.dlon);
                for (int a = 0; a < 2; ++a)
                    for (int b = 0; b < 2; ++b)
                        if (w.index.emplace(key2(i + a, jj + b), (uint32_t)w.keys.size()).second) w.keys.push_back({i + a, jj + b});
            }
            w.lat_h.assign(w.keys.size(), NAN);
        }
    }
    w.read_ms = (qpc_us() - t0) / 1000.0;
    j.ok = true;
}

float lamp_ground(const TileWork& w, const lamps::RoadLamp& l) {
    if (!w.keys.empty()) {
        double fi = (l.lat - w.lat0) / w.dlat, fj = (l.lon - w.lon0) / w.dlon;
        int i = (int)std::floor(fi), jj = (int)std::floor(fj);
        double ti = fi - i, tj = fj - jj, h = 0, wt = 0;
        for (int a = 0; a < 2; ++a)
            for (int b = 0; b < 2; ++b) {
                auto it = w.index.find(key2(i + a, jj + b));
                if (it == w.index.end()) continue;
                float v = w.lat_h[it->second];
                if (std::isnan(v)) continue;
                double k = (a ? ti : 1 - ti) * (b ? tj : 1 - tj) + 1e-6;
                h += v * k;
                wt += k;
            }
        if (wt > 0.5) return (float)(h / wt);
    }
    return w.elev.at(l.lat, l.lon);
}

// Lights of `idx` lamps in the frame of a cell anchored at (lat, lon, h), merged at `cell_m`.
std::shared_ptr<const Lights> cell_lights(const TileWork& w, const std::vector<uint32_t>& idx, const std::vector<float>& ground, double lat, double lon,
                                          double h, float cell_m) {
    Vec3 e, n, u;
    geo::enu_axes(lat, lon, e, n, u);
    Vec3 O = geo::to_ecef(lat, lon, h);
    std::vector<spike::SrcLamp> src;
    src.reserve(idx.size());
    for (uint32_t i : idx) {
        const auto& l = w.lamps[i];
        Vec3 d = geo::to_ecef(l.lat, l.lon, ground[i] + l.head_m) - O;
        src.push_back({(float)d.dot(e), (float)d.dot(u), (float)-d.dot(n), l.color, l.level, kKindCd[l.kind % lamps::kNumKinds] * spike::kLevel[l.level & 3], l.far_only,
                       (uint8_t)(l.kind == lamps::kKindHeadlights || l.kind == lamps::kKindTaillights ? 1 : l.kind == lamps::kKindHouse ? 2 : 0)});
    }
    auto lv = spike::build_lod_levels(src, {{0, 0, cell_m}});
    return std::make_shared<const Lights>(std::move(lv[0].lights));
}

void job_build(Job& j) {
    TileWork& w = *j.work;
    double t0 = qpc_us();
    std::vector<float> ground(w.lamps.size());
    for (size_t i = 0; i < w.lamps.size(); ++i) ground[i] = lamp_ground(w, w.lamps[i]);
    // Quadtree over the tile: node (depth d, ix, iy) covers 1/2^d degree. Leaves first, then parents by key.
    const int N = 1 << kTreeDepth;
    struct Acc { double la = 0, lo = 0, h = 0; std::vector<uint32_t> idx; };
    std::vector<std::map<uint32_t, Acc>> lvl(kTreeDepth + 1);
    for (uint32_t i = 0; i < w.lamps.size(); ++i) {
        const auto& l = w.lamps[i];
        int ix = std::clamp((int)((l.lon - w.lon) * N), 0, N - 1), iy = std::clamp((int)((l.lat - w.lat) * N), 0, N - 1);
        double hh = ground[i] + l.head_m;
        for (int d = kTreeDepth; d >= 0; --d) {
            int sh = kTreeDepth - d;
            Acc& a = lvl[d][((uint32_t)(iy >> sh) << 16) | (uint32_t)(ix >> sh)];
            a.la += l.lat; a.lo += l.lon; a.h += hh; a.idx.push_back(i);
        }
    }
    auto radius = [&](double la, double lo, double s, double w_, double n_, double e_) {
        double r = 0;
        for (double cla : {s, n_})
            for (double clo : {w_, e_}) r = std::max(r, ground_dist(la, lo, cla, clo));
        return r;
    };
    const double kx = 111320.0 * std::cos((w.lat + 0.5) * geo::kDeg);
    std::vector<std::map<uint32_t, int>> pos(kTreeDepth + 1);
    char name[48];
    for (int d = 0; d <= kTreeDepth; ++d) {
        const double deg = 1.0 / (1 << d);
        for (auto& [key, a] : lvl[d]) {
            int ix = int(key & 0xFFFF), iy = int(key >> 16);
            double s = w.lat + iy * deg, wst = w.lon + ix * deg;
            CellBuild cb;
            cb.level = d;
            cb.parent = d ? pos[d - 1].at(((uint32_t)(iy >> 1) << 16) | (uint32_t)(ix >> 1)) : -1;
            size_t n = a.idx.size();
            cb.lat = a.la / n;
            cb.lon = a.lo / n;
            cb.h = a.h / n;
            cb.radius = radius(cb.lat, cb.lon, s, wst, s + deg, wst + deg);
            cb.size_m = std::max(deg * 110574.0, deg * kx);
            std::snprintf(name, sizeof name, "q%d_%d_%d", d, ix, iy);
            cb.name = name;
            cb.src = cell_lights(w, a.idx, ground, cb.lat, cb.lon, cb.h, premerge_for(d, cb.size_m));
            pos[d][key] = (int)w.cells.size();
            w.cells.push_back(std::move(cb));
        }
        lvl[d].clear();  // free index lists as we go
    }
    w.lamps.clear();
    w.lamps.shrink_to_fit();
    std::string dir = g_gen_dir + j.path;  // tile folder; its objects name lamp_alb.png next to them
    CreateDirectoryA(dir.c_str(), nullptr);
    spike::write_palette_textures(dir + "\\");
    w.build_ms = (qpc_us() - t0) / 1000.0;
    j.ok = true;
}

void job_write(Job& j) {
    const Lights& in = *j.src;
    Lights merged;
    const Lights* use = &in;
    if (j.cell_m > 0) { merged = spike::merge_lights(in, j.cell_m); use = &merged; }
    else {  // nearest band: X-Plane's own cars and buildings are there, so leave out far-only traffic and lots
        for (const auto& l : in) if (!l.far_only) merged.push_back(l);
        use = &merged;
    }
    std::vector<spike::LodLevel> one = {{j.lod_near, 1000000, *use}};
    spike::LightFx fx;
    fx.dusk_dataref = kDuskDataref;
    fx.night_dataref = kNightDataref;
    fx.flicker_dataref = kFlickerDataref;
    fx.night_off = j.night.off;
    // Late at night (00:30-05:00) roads empty and households sleep, everywhere: most traffic and about half
    // of the house light are gone.
    fx.cls_night_off[1] = 0.65f;
    fx.cls_night_off[2] = 0.5f;
    fx.night_dim = j.night.dim;
    fx.cd_scale = g_cd_scale.load();
    fx.flicker = j.band == 0;  // single lamps only: a merged far light is many lamps
    // Aiming tested 2026-12-11: X-Plane's directional falloff is far stronger than its notes suggest; from 2,000 m
    // most of the city is seen at a shallow angle and the far lamps faded. Off: lamps shine evenly again.
    fx.aim = false;
    spike::FxCounts fc;
    j.ok = spike::write_lights_fx(j.path, one, fx, &fc);
    j.flick = (uint32_t)fc.flicker;
    j.count = (uint32_t)use->size();
}

void delete_dir(const std::string& dir) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileA((dir + "\\" + fd.cFileName).c_str());
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir.c_str());
}

void worker_main(int id) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (id == 0) {
        g_packs = scen::scenery_pack_order(g_xp_root);
        g_lib.load(g_packs, g_xp_root);
        bool hide = false;
        for (auto& pk : g_packs)
            if (pk.find("LumenGrid_hide_default_streetlights") != std::string::npos) hide = true;
        g_pack_note = hide ? "WARNING: the old LumenGrid_hide_default_streetlights pack is still installed: X-Plane's near street lamps and their road "
                             "light are hidden. Remove it (tools/install_hide_pack.ps1 -Remove) and restart X-Plane."
                           : "X-Plane draws street lamps (and their road light) up close; LumenGrid takes over where they fade.";
        g_scenery_ready = true;
    }
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> lk(g_mx);
            g_cv.wait(lk, [&] {
                if (g_quit) return true;
                for (auto& x : g_jobs)
                    if (id == 0 || x.type == J_WRITE || x.type == J_DELETE_DIR) return true;
                return false;
            });
            if (g_quit) return;
            int best = -1;
            for (int i = 0; i < (int)g_jobs.size(); ++i) {
                if (id != 0 && g_jobs[i].type != J_WRITE && g_jobs[i].type != J_DELETE_DIR) continue;
                if (best < 0 || g_jobs[i].prio < g_jobs[best].prio) best = i;
            }
            j = std::move(g_jobs[best]);
            g_jobs.erase(g_jobs.begin() + best);
            ++g_jobs_running;
        }
        switch (j.type) {
            case J_READ: job_read(j); break;
            case J_BUILD: job_build(j); break;
            case J_WRITE: job_write(j); break;
            case J_DELETE_DIR: delete_dir(j.path); j.ok = true; break;
        }
        std::lock_guard<std::mutex> lk(g_mx);
        --g_jobs_running;
        g_done.push_back(std::move(j));
    }
}

// ---- main-thread state --------------------------------------------------------------------------
XPLMProbeRef g_probe = nullptr;
XPLMFlightLoopID g_loop = nullptr;
XPLMDataRef dr_px, dr_py, dr_pz;  // aircraft local position (the view is not placed yet while X-Plane loads)
double g_cx = 0, g_cy = 0, g_cz = 0;  // where lamps are chosen from: the camera, or the aircraft during preload
bool g_preload_pending = false;
double g_pre_lat = 0, g_pre_lon = 0, g_pre_t = -1e18;  // where and when the last preload ran
bool g_pre_redone = false;
XPLMDataRef dr_zulu, dr_gpu, dr_vx, dr_vy, dr_vz, dr_lat_ref, dr_lon_ref, dr_sun, dr_xp_lights, dr_dusk_own;
float g_fx[3] = {1.0f, 0.0f, 0.0f};  // dusk, night, flicker: the values every instance gets
float& g_dusk = g_fx[0];
uint32_t g_ver_all = 1, g_ver_flick = 1;  // bumped on a change; see pace_fx()
float fx_get(void* ref) { return g_fx[(intptr_t)ref]; }
XPLMDataRef dr_night_own = nullptr, dr_flicker_own = nullptr, dr_local_time = nullptr, dr_run_time = nullptr;
// Per-step plugin time for the status line (sum and max over the window, microseconds).
enum { S_TILES, S_DONE, S_PROBE, S_WALK, S_LOAD, S_UNLOAD, kSteps };
double g_step_sum[kSteps] = {}, g_step_max[kSteps] = {};
inline void step_time(int k, double us) { g_step_sum[k] += us; g_step_max[k] = std::max(g_step_max[k], us); }
XPLMMenuID g_menu = nullptr;
int g_mi_on = 0, g_mi_off = 0;
bool g_on = true;
double g_cam_lat = 0, g_cam_lon = 0, g_cam_alt = 0, g_radius = kMinRadiusM, g_vis_radius = kMinRadiusM;
double g_ref_x = NAN, g_ref_y = 0, g_ref_z = 0;
double g_last_tile_update = 0;
lamps::PlaceOptions g_opt;  // menu: which lights to place
int g_range_km = 0;         // settings: how far out lamps are shown (0: to the horizon)
int g_reload_n = 0;          // bumped when the options change: tiles are read again into new folders
uint32_t g_frame = 0;
int g_loads_pending = 0, g_loads_failed = 0;
bool g_sync_load = false;
int g_pose_budget = 0;  // pose precomputes left this frame  // preload while X-Plane loads: objects load at once, not in the background
size_t g_loads_done = 0, g_unloads = 0, g_writes_done = 0, g_swaps = 0, g_tiles_built = 0, g_unload_cursor = 0;
double g_probe_ms = 0;

struct LoadRef { int cell; uint32_t gen; int band; uint16_t wg; };
// Light-file generation: bumped when the brightness changes, so every band is written again under a new name
// (X-Plane keeps loaded objects by path) and swapped in place while the old one stays on screen.
uint16_t g_wgen = 0;
void band_suffix(char* out, size_t n, int band, uint16_t wg) {
    if (wg) std::snprintf(out, n, "_%d_w%u.obj", band, (unsigned)wg);
    else std::snprintf(out, n, "_%d.obj", band);
}
struct LoadReq { double prio; int cell; int band; };
std::vector<LoadReq> g_load_reqs;

void free_cell(int ci) {
    Cell& c = g_cells[ci];
    if (c.inst) { XPLMDestroyInstance(c.inst); c.inst = nullptr; }
    for (auto& o : c.obj)
        if (o) { XPLMUnloadObject(o); o = nullptr; ++g_unloads; }
    c = Cell{};
    c.gen = g_cells[ci].gen + 1;
    g_free_cells.push_back(ci);
}

int alloc_cell() {
    if (!g_free_cells.empty()) {
        int i = g_free_cells.back();
        g_free_cells.pop_back();
        uint32_t gen = g_cells[i].gen + 1;
        g_cells[i] = Cell{};
        g_cells[i].gen = gen;
        g_cells[i].alive = true;
        return i;
    }
    g_cells.emplace_back();
    g_cells.back().alive = true;
    return (int)g_cells.size() - 1;
}

void loaded_cb(XPLMObjectRef obj, void* ref) {
    LoadRef* r = (LoadRef*)ref;
    --g_loads_pending;
    bool mine = r->cell >= 0 && r->cell < (int)g_cells.size() && g_cells[r->cell].alive && g_cells[r->cell].gen == r->gen;
    if (!obj) ++g_loads_failed;
    else if (!mine) XPLMUnloadObject(obj);
    else {
        Cell& c = g_cells[r->cell];
        const int b = r->band;
        if (r->wg != c.wg[b]) {  // finished after a brightness change: only a stand-in until the new file loads
            if (c.obj[b]) XPLMUnloadObject(obj);
            else { c.obj[b] = obj; c.stale[b] = true; }
        } else {
            if (c.obj[b]) {  // swap in place of the older brightness
                if (c.cur == b && c.inst) { XPLMDestroyInstance(c.inst); c.inst = nullptr; c.cur = -1; }
                XPLMUnloadObject(c.obj[b]);
            }
            c.obj[b] = obj;
            c.stale[b] = false;
        }
        ++g_loads_done;
    }
    if (mine) g_cells[r->cell].loading[r->band] = false;
    delete r;
}

XPLMDrawInfoDouble_t cell_pose(const Cell& c) {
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

// X-Plane moves its local origin now and then; it publishes the origin's lat/lon. Cached local positions
// are recomputed only when that changes (a far reference point jitters and forced it every frame).
size_t g_origin_resets = 0;
void check_origin() {
    double la = XPLMGetDataf(dr_lat_ref), lo = XPLMGetDataf(dr_lon_ref);
    if (std::isnan(g_ref_x) || la != g_ref_y || lo != g_ref_z) {
        g_ref_x = 0; g_ref_y = la; g_ref_z = lo;
        for (auto& c : g_cells) c.pos_ok = c.pose_ok = false;
        ++g_origin_resets;
    }
}

// Nearest distance from the camera to anything in the cell (centre distance minus its radius).
double cell_near(Cell& c, double cx, double cy, double cz) {
    if (!c.pos_ok) { XPLMWorldToLocal(c.lat, c.lon, c.h, &c.lx, &c.ly, &c.lz); c.pos_ok = true; }
    double dx = c.lx - cx, dy = c.ly - cy, dz = c.lz - cz;
    c.near_m = std::max(0.0, std::sqrt(dx * dx + dy * dy + dz * dz) - c.radius);
    return c.near_m;
}

int want_band(const Cell& c) {
    int lo = 0, hi = kNumBands - 1;
    for (int b = lo; b < hi; ++b) {
        double edge = kBands[b].far_m;
        if (c.want >= 0) edge *= (b < c.want) ? (1 - kHyst) : (1 + kHyst);
        if (c.near_m < edge) return b;
    }
    return hi;
}

// Make band b of cell ci available: write its file (worker), then load it (nearest first).
void ensure(int ci, int b) {
    Cell& c = g_cells[ci];
    c.stamp = g_frame;
    if (c.fstate[b] == 0) {
        c.fstate[b] = 1;
        Job j;
        j.type = J_WRITE;
        j.prio = c.near_m;
        j.cell = ci;
        j.gen = c.gen;
        j.band = b;
        j.src = c.src;
        j.cell_m = kBands[b].cell_m > c.premerge ? kBands[b].cell_m : 0.0f;
        // Within ~4 km: the closest ring belongs to X-Plane's own lamps. X-Plane switches a whole object by the
        // distance to its centre, so a block only appears once even its nearest lamp is past X-Plane's range
        // (centre distance 750 m + the block's radius); otherwise its near side doubled X-Plane's lamps.
        j.lod_near = b <= 1 ? kXpLampLodM + (float)c.radius : 0.0f;
        j.night = lamps::night_policy(c.lat, c.lon);
        j.wgen = c.wg[b] = g_wgen;
        char suffix[24];
        band_suffix(suffix, sizeof suffix, b, g_wgen);
        j.path = g_gen_dir + c.path + suffix;
        push_job(std::move(j));
    } else if (c.fstate[b] == 2 && (!c.obj[b] || c.stale[b]) && !c.loading[b]) {
        g_load_reqs.push_back({c.near_m, ci, b});
    }
    // Ready before it is shown, but at most ~150 per frame: each costs 7 coordinate conversions, and a big
    // detail switch asked for thousands at once (walk spikes up to ~13 ms). apply() does any still missing.
    if (c.fstate[b] == 2 && !c.pose_ok && (g_sync_load || g_pose_budget-- > 0)) { c.pose = cell_pose(c); c.pose_ok = true; }
}

// Loaded band to show: the wanted one, else the nearest coarser, else the nearest finer.
int show_band(const Cell& c) {
    int lo = 0, hi = kNumBands - 1;
    if (c.want < 0) return -1;
    for (int b = c.want; b <= hi; ++b) if (c.obj[b]) return b;
    for (int b = c.want - 1; b >= lo; --b) if (c.obj[b]) return b;
    return -1;
}

void visit(int ci, double cx, double cy, double cz) {
    Cell& c = g_cells[ci];
    cell_near(c, cx, cy, cz);
    if (c.near_m > g_vis_radius) {  // beyond the visible radius: prepare the farthest band, but draw nothing yet
        c.want = -1;
        ensure(ci, kNumBands - 1);
        return;
    }
    c.want = want_band(c);
    ensure(ci, c.want);
    if (c.want > 0 && c.near_m < kBands[c.want - 1].far_m * 1.2) ensure(ci, c.want - 1);
}

// Per frame: walk every ready tile's level tree and decide what each cell should show. A parent hands over
// to its children (or back) only when everything it hands over to is loaded, and the whole switch is
// applied in the same frame, so nothing goes dark and nothing shows twice.
// Only subtrees that were split can hold anything shown: everything else is skipped, so a frame touches
// the pieces in use, not the whole tree (a full walk of ~250,000 pieces cost 13-15 ms per frame).
void deactivate(Node& n) {
    g_cells[n.cell].tgt = -1;
    if (!n.sub) return;
    n.sub = false;
    for (Node& k : n.kids) deactivate(k);
}

void walk(Node& n, double cx, double cy, double cz) {
    Cell& c = g_cells[n.cell];
    if (n.kids.empty()) { c.tgt = show_band(c); return; }
    const double split = kSplitK * c.size_m;
    if (c.near_m < split * 1.3 || n.sub)
        for (Node& k : n.kids) visit(k.cell, cx, cy, cz);  // prefetch the next level
    bool want_sub = n.sub ? c.near_m < split * (1 + kHyst) : c.near_m < split * (1 - kHyst);
    if (want_sub != n.sub) {
        bool ready = true;
        if (want_sub) {
            for (Node& k : n.kids)
                if (show_band(g_cells[k.cell]) < 0) { ready = false; break; }
        } else ready = show_band(c) >= 0;
        if (ready) n.sub = want_sub;
    }
    if (n.sub) n.kids_live = true;
    if (n.sub) {
        c.tgt = -1;
        for (Node& k : n.kids) walk(k, cx, cy, cz);
    } else {
        c.tgt = show_band(c);
        for (Node& k : n.kids) deactivate(k);
    }
}

void apply(Node& n) {
    Cell& c = g_cells[n.cell];
    int tgt = g_on ? c.tgt : -1;
    if (tgt != c.cur) {
        if (c.inst) { XPLMDestroyInstance(c.inst); c.inst = nullptr; }
        c.cur = tgt;
        if (c.cur >= 0) {
            if (!c.pose_ok) { c.pose = cell_pose(c); c.pose_ok = true; }
            const char* drefs[] = {kDuskDataref, kNightDataref, kFlickerDataref, nullptr};
            c.inst = XPLMCreateInstance(c.obj[c.cur], drefs);
            XPLMInstanceSetAutoShift(c.inst);
            XPLMInstanceSetPositionDouble(c.inst, &c.pose, g_fx);
            c.ver_all = g_ver_all;
            c.ver_flick = g_ver_flick;
        }
        ++g_swaps;
    }
    if (n.sub || n.kids_live) {  // one more pass after a merge, to take the children's instances away
        for (Node& k : n.kids) apply(k);
        n.kids_live = n.sub;
    }
}

void select_lamps() {
    double t_sel0 = qpc_us();
    double cx = g_cx, cy = g_cy, cz = g_cz;
    g_load_reqs.clear();
    g_pose_budget = 150;
    for (auto& [k, t] : g_tiles) {
        if (t.state != T_READY || t.root.cell < 0) continue;
        visit(t.root.cell, cx, cy, cz);
        walk(t.root, cx, cy, cz);
        apply(t.root);
    }
    double t_walk = qpc_us();
    step_time(S_WALK, t_walk - t_sel0);
    std::sort(g_load_reqs.begin(), g_load_reqs.end(), [](const LoadReq& a, const LoadReq& b) { return a.prio < b.prio; });
    for (const LoadReq& r : g_load_reqs) {
        if (g_loads_pending >= kMaxInFlight) break;
        Cell& c = g_cells[r.cell];
        if ((c.obj[r.band] && !c.stale[r.band]) || c.loading[r.band]) continue;
        c.loading[r.band] = true;
        ++g_loads_pending;
        char suffix[24];
        band_suffix(suffix, sizeof suffix, r.band, c.wg[r.band]);
        std::string p = g_rel_gen + c.path + suffix;
        for (auto& ch : p)
            if (ch == '\\') ch = '/';
        if (g_sync_load) loaded_cb(XPLMLoadObject(p.c_str()), new LoadRef{r.cell, c.gen, r.band, c.wg[r.band]});
        else XPLMLoadObjectAsync(p.c_str(), loaded_cb, new LoadRef{r.cell, c.gen, r.band, c.wg[r.band]});
    }
    double t_load = qpc_us();
    step_time(S_LOAD, t_load - t_walk);
    // Unload objects nobody needs any more (512 cells per frame, round robin).
    for (int n = 0; n < 512 && !g_cells.empty(); ++n) {
        int ci = (int)(g_unload_cursor++ % g_cells.size());
        Cell& c = g_cells[ci];
        if (!c.alive) continue;
        bool reach = g_frame - c.stamp < 90;
        for (int b = 0; b < kNumBands; ++b) {
            if (!c.obj[b] || b == c.cur) continue;
            bool keep = reach && std::abs(b - c.want) <= 1;
            if (c.level == 0 && b == c.want) keep = true;  // the tile's own object stays (cheap, far view)
            if (c.want < 0 && b == kNumBands - 1) keep = reach;  // prepared just past the horizon: keep, don't reload
            if (!keep) { XPLMUnloadObject(c.obj[b]); c.obj[b] = nullptr; ++g_unloads; }
        }
    }
    step_time(S_UNLOAD, qpc_us() - t_load);
}

void destroy_all_instances() {
    for (auto& c : g_cells)
        if (c.inst) { XPLMDestroyInstance(c.inst); c.inst = nullptr; c.cur = -1; }
}

void free_node(Node& n) {
    if (n.cell >= 0) free_cell(n.cell);
    for (Node& k : n.kids) free_node(k);
    n = Node{};
}

// ---- tiles: which ones, and their build pipeline ------------------------------------------------
double tile_near(int lat, int lon) {
    double la = std::clamp(g_cam_lat, (double)lat, lat + 1.0), lo = std::clamp(g_cam_lon, (double)lon, lon + 1.0);
    return ground_dist(g_cam_lat, g_cam_lon, la, lo);
}

void abort_setup(Tile& t);
void update_tiles() {
    // Horizon distance from the camera height, plus 30 km so lamps just below the horizon still show.
    // Tiles are read and built ahead of that (a quarter of the horizon further, at least 40 km), so at cruise
    // the far city blocks are ready before they come into view instead of appearing one by one.
    const double horizon = std::sqrt(2.0 * 6371000.0 * std::max(g_cam_alt, 50.0));
    g_vis_radius = std::clamp(horizon + 30000.0, kMinRadiusM, kMaxRadiusM);
    if (g_range_km > 0) g_vis_radius = std::max(kMinRadiusM, std::min(g_vis_radius, g_range_km * 1000.0));  // user distance limit
    g_radius = std::clamp(g_vis_radius + std::max(40000.0, 0.25 * horizon), kMinRadiusM, kMaxRadiusM);
    double dlat = g_radius / 110574.0, dlon = g_radius / (111320.0 * std::max(0.05, std::cos(g_cam_lat * geo::kDeg)));
    for (int la = (int)std::floor(g_cam_lat - dlat); la <= (int)std::floor(g_cam_lat + dlat); ++la)
        for (int lo = (int)std::floor(g_cam_lon - dlon); lo <= (int)std::floor(g_cam_lon + dlon); ++lo) {
            if (la < -90 || la > 89) continue;
            int lon = ((lo + 180) % 360 + 360) % 360 - 180;
            double d = tile_near(la, lon);
            if (d > g_radius) continue;
            auto key = std::make_pair(la, lon);
            if (g_tiles.count(key)) continue;
            Tile t;
            t.lat = la;
            t.lon = lon;
            t.gen = ++g_tile_gen;
            t.near_m = d;
            char dir[32];
            if (g_reload_n) std::snprintf(dir, sizeof dir, "t%+03d%+04d_r%d", la, lon, g_reload_n);
            else std::snprintf(dir, sizeof dir, "t%+03d%+04d", la, lon);
            t.dir = dir;
            t.work = std::make_shared<TileWork>();
            t.work->lat = la;
            t.work->lon = lon;
            t.work->probe = d < kProbeM;
            t.work->opt = g_opt;
            t.state = T_READING;
            Job j;
            j.type = J_READ;
            j.prio = d;
            j.lat = la;
            j.lon = lon;
            j.gen = t.gen;
            j.work = t.work;
            push_job(std::move(j));
            g_tiles.emplace(key, std::move(t));
        }
    // Unload tiles well past the radius.
    for (auto it = g_tiles.begin(); it != g_tiles.end();) {
        Tile& t = it->second;
        t.near_m = tile_near(t.lat, t.lon);
        if (t.near_m < g_radius + 60000.0) { ++it; continue; }
        abort_setup(t);
        free_node(t.root);
        if (t.state == T_READY || t.state == T_SETUP) {
            Job j;
            j.type = J_DELETE_DIR;
            j.prio = 1e12;
            j.path = g_gen_dir + t.dir;
            push_job(std::move(j));
        }
        log("stream: tile %+03d%+04d unloaded (%.0f km away)", t.lat, t.lon, t.near_m / 1000);
        it = g_tiles.erase(it);
    }
}

// Turns a built tile into live cells. Big tiles have 60,000+ cells, which took up to ~18 ms in one frame:
// done in slices of about 1 ms per frame instead (no limit while preloading). Returns true when finished.
bool finish_tile_build(Tile& t, double budget_us) {
    TileWork& w = *t.work;
    double t0 = qpc_us();
    if (w.cell_of.size() != w.cells.size()) {
        w.cell_of.assign(w.cells.size(), -1);
        w.kids.assign(w.cells.size(), {});
    }
    std::vector<int>& cell_of = w.cell_of;
    std::vector<std::vector<int>>& kids = w.kids;
    for (size_t& i = w.setup_i; i < w.cells.size(); ++i) {
        if ((i & 255) == 0 && i > 0 && qpc_us() - t0 > budget_us) return false;
        const CellBuild& cb = w.cells[i];
        int ci = alloc_cell();
        Cell& c = g_cells[ci];
        c.level = cb.level;
        c.size_m = cb.size_m;
        c.premerge = premerge_for(cb.level, cb.size_m);
        c.lat = cb.lat;
        c.lon = cb.lon;
        c.h = cb.h;
        c.radius = cb.radius;
        c.src = cb.src;
        c.path = t.dir + "\\" + cb.name;
        c.stamp = g_frame;
        cell_of[i] = ci;
        if (cb.parent >= 0) kids[cb.parent].push_back((int)i);
    }
    struct B {
        static void build(Node& n, int i, const std::vector<int>& cell_of, const std::vector<std::vector<int>>& kids) {
            n.cell = cell_of[i];
            n.kids.resize(kids[i].size());
            for (size_t k = 0; k < kids[i].size(); ++k) build(n.kids[k], kids[i][k], cell_of, kids);
        }
    };
    if (!w.cells.empty()) B::build(t.root, 0, cell_of, kids);
    t.cells = w.cells.size();
    t.state = T_READY;
    ++g_tiles_built;
    log("stream: tile %+03d%+04d ready: %zu lamps, %zu road km, read %.0f ms + build %.0f ms, %zu cells, ground %s (%zu DSF terrain points), lamp mix: %s%s", t.lat, t.lon,
        t.lamps, (size_t)w.st.road_km, w.read_ms, w.build_ms, t.cells, w.keys.empty() ? "from DSF mesh" : "probed", w.elev.samples,
        lamps::region_mix(t.lat + 0.5, t.lon + 0.5).name, w.elev.ok() || !w.keys.empty() ? "" : " - NO ground height source: lamps at sea level");
    t.work.reset();
    return true;
}

// Frees the cells a tile in setup has made so far (the tree is not built yet, so free_node cannot).
void abort_setup(Tile& t) {
    if (t.state != T_SETUP || !t.work) return;
    for (size_t i = 0; i < t.work->setup_i && i < t.work->cell_of.size(); ++i)
        if (t.work->cell_of[i] >= 0) free_cell(t.work->cell_of[i]);
}

// Options changed: drop every tile and read them again (new folder names, so a late delete of an old folder
// can never hit the new files). Lights come back nearest first within a few seconds.
void reload_all_tiles() {
    for (auto& [k, t] : g_tiles) {
        abort_setup(t);
        free_node(t.root);
        if (t.state == T_READY || t.state == T_SETUP) {
            Job j;
            j.type = J_DELETE_DIR;
            j.prio = 1e12;
            j.path = g_gen_dir + t.dir;
            push_job(std::move(j));
        }
    }
    g_tiles.clear();
    ++g_reload_n;
    g_last_tile_update = 0;
    log("stream: light options changed - reloading lamps");
}

// Brightness changed: the lamps stay where they are, only their light files are written again. Each band
// keeps showing the old file until the new one is loaded, then swaps, so nothing goes dark.
void refresh_light_files() {
    ++g_wgen;
    for (Cell& c : g_cells) {
        if (!c.alive) continue;
        for (int b = 0; b < kNumBands; ++b) {
            if (c.fstate[b] != 0) c.fstate[b] = 0;
            if (c.obj[b]) c.stale[b] = true;
        }
    }
    log("stream: brightness changed - rewriting light files (generation %u)", (unsigned)g_wgen);
}

void setup_tiles() {
    double t0 = qpc_us(), budget = g_sync_load ? 1e9 : 1000.0;
    for (auto& [k, t] : g_tiles) {
        if (t.state != T_SETUP) continue;
        double left = budget - (qpc_us() - t0);
        if (left <= 0 || !finish_tile_build(t, left)) break;
    }
}

void process_done() {
    std::vector<Job> done;
    {
        std::lock_guard<std::mutex> lk(g_mx);
        done.swap(g_done);
    }
    for (Job& j : done) {
        if (j.type == J_WRITE) {
            if (j.cell < 0 || j.cell >= (int)g_cells.size()) continue;
            Cell& c = g_cells[j.cell];
            if (!c.alive || c.gen != j.gen || c.wg[j.band] != j.wgen) continue;  // freed, or written before a brightness change
            c.fstate[j.band] = j.ok ? 2 : 3;
            c.lights[j.band] = j.count;
            c.flick[j.band] = j.flick > 0;
            ++g_writes_done;
            continue;
        }
        if (j.type == J_DELETE_DIR) continue;
        auto it = g_tiles.find({j.lat, j.lon});
        if (it == g_tiles.end() || it->second.gen != j.gen) continue;  // tile unloaded meanwhile
        Tile& t = it->second;
        if (j.type == J_READ) {
            TileWork& w = *t.work;
            t.lamps = w.lamps.size();
            if (w.lamps.empty()) {
                t.state = T_EMPTY;
                t.work.reset();
                continue;
            }
            t.state = w.keys.empty() ? T_BUILDING : T_PROBE;
            if (t.state == T_BUILDING) {
                Job b;
                b.type = J_BUILD;
                b.prio = t.near_m;
                b.lat = t.lat;
                b.lon = t.lon;
                b.gen = t.gen;
                b.work = t.work;
                b.path = t.dir;
                push_job(std::move(b));
            }
        } else if (j.type == J_BUILD) {
            t.state = T_SETUP;
        }
    }
}

// Terrain probes for near tiles, 2 ms per frame in total.
void probe_tiles() {
    double t0 = qpc_us();
    XPLMProbeInfo_t info;
    info.structSize = sizeof info;
    for (auto& [k, t] : g_tiles) {
        if (t.state != T_PROBE) continue;
        TileWork& w = *t.work;
        while (w.probed < w.keys.size()) {
            auto [i, jj] = w.keys[w.probed];
            double x, y, z;
            XPLMWorldToLocal(w.lat0 + i * w.dlat, w.lon0 + jj * w.dlon, 0, &x, &y, &z);
            if (XPLMProbeTerrainXYZ(g_probe, (float)x, (float)y, (float)z, &info) == xplm_ProbeHitTerrain) {
                double la, lo, alt;
                XPLMLocalToWorld(info.locationX, info.locationY, info.locationZ, &la, &lo, &alt);
                w.lat_h[w.probed] = (float)alt;
            } else ++w.probe_miss;
            ++w.probed;
            // X-Plane's probe is usually ~3 us but can take a millisecond or more (terrain still paging in):
            // check the clock every 8 probes, and leave sooner while the sim is flying than while it is loading.
            if ((w.probed & 7) == 0 && qpc_us() - t0 > (g_sync_load ? 50000.0 : 1000.0)) break;
        }
        if (w.probed >= w.keys.size()) {
            t.state = T_BUILDING;
            Job b;
            b.type = J_BUILD;
            b.prio = t.near_m;
            b.lat = t.lat;
            b.lon = t.lon;
            b.gen = t.gen;
            b.work = t.work;
            b.path = t.dir;
            push_job(std::move(b));
        }
        if (qpc_us() - t0 > (g_sync_load ? 50000.0 : 1000.0)) break;
    }
    g_probe_ms += (qpc_us() - t0) / 1000.0;
}

// ---- measurement --------------------------------------------------------------------------------
std::atomic<double> g_tsc_hz{0};
HANDLE g_main_thread = nullptr;
struct Sample { float main_cpu_ms, frame_ms, gpu_ms, plugin_us; };
std::vector<Sample> g_win;
double g_last_frame_qpc = 0;
ULONG64 g_last_cycles = 0;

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

size_t held_lights(size_t per_level[kNumLevels] = nullptr, size_t inst_level[kNumLevels] = nullptr) {
    size_t n = 0;
    for (auto& c : g_cells) {
        if (!c.alive || !c.inst || c.cur < 0) continue;
        n += c.lights[c.cur];
        if (per_level) per_level[c.level] += c.lights[c.cur];
        if (inst_level) ++inst_level[c.level];
    }
    return n;
}

struct Bench { bool running = false; int step = 0; double t0 = 0; std::vector<Sample> acc; std::vector<float> p50[2], p95[2], held[2], plug[2]; };
Bench g_bench;
const bool kBenchOn[] = {false, true, false, true, false, true};
constexpr int kBenchSteps = 6;
std::vector<std::string> g_csv;

void set_on(bool on) {
    g_on = on;
    if (!on) destroy_all_instances();
    XPLMCheckMenuItem(g_menu, g_mi_on, on ? xplm_Menu_Checked : xplm_Menu_Unchecked);
    XPLMCheckMenuItem(g_menu, g_mi_off, on ? xplm_Menu_Unchecked : xplm_Menu_Checked);
}

void dump_csv() {
    std::string path = g_dir + "stream_bench.csv";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fputs("mode,frames,main_cpu_ms_avg,main_cpu_ms_p50,main_cpu_ms_p95,frame_ms_avg,frame_ms_p95,gpu_ms_avg,plugin_us_avg,plugin_us_max,lights_held\n", f);
    for (auto& r : g_csv) { std::fputs(r.c_str(), f); std::fputc('\n', f); }
    std::fclose(f);
}

void bench_frame(const Sample& s, double now) {
    double t = (now - g_bench.t0) / 1e6;
    bool on = kBenchOn[g_bench.step];
    if (t > 4.0 && s.frame_ms > 0) g_bench.acc.push_back(s);
    if (t <= 12.0) return;
    size_t held = held_lights();
    std::string row = summarize(on ? "ON" : "OFF", g_bench.acc) + "," + std::to_string(held);
    g_csv.push_back(row);
    log("stream: BENCH round %d %s", g_bench.step / 2 + 1, row.c_str());
    std::vector<float> cpu, pl;
    for (auto& x : g_bench.acc) { cpu.push_back(x.main_cpu_ms); pl.push_back(x.plugin_us); }
    g_bench.p50[on].push_back(pctl(cpu, 0.5));
    g_bench.p95[on].push_back(pctl(cpu, 0.95));
    g_bench.plug[on].push_back(pctl(pl, 0.5));
    g_bench.held[on].push_back((float)held);
    g_bench.acc.clear();
    if (++g_bench.step < kBenchSteps) {
        set_on(kBenchOn[g_bench.step]);
        g_bench.t0 = qpc_us();
        return;
    }
    g_bench.running = false;
    set_on(true);
    char buf[300];
    std::snprintf(buf, sizeof buf, "SUMMARY,ON,delta_p50=%+.2f ms,delta_p95=%+.2f ms,lights_held=%.0f,plugin_us_p50_on=%.1f,plugin_us_p50_off=%.1f",
                  pctl(g_bench.p50[1], 0.5) - pctl(g_bench.p50[0], 0.5), pctl(g_bench.p95[1], 0.5) - pctl(g_bench.p95[0], 0.5), pctl(g_bench.held[1], 0.5),
                  pctl(g_bench.plug[1], 0.5), pctl(g_bench.plug[0], 0.5));
    g_csv.push_back(buf);
    log("stream: %s", buf);
    dump_csv();
}

// Sends the current effect values to instances (only those holding a flickering lamp when `flicker_only`).
// A change of dusk/night (all instances) or flicker (instances holding a failing lamp) is only recorded here;
// pace_fx() hands it to the instances a few at a time. Telling ~1,000 instances in one frame cost 7-14 ms
// every 2 s (the flicker step), a hitch users noticed in 1.1.0.
size_t g_fx_cursor = 0;
void push_fx(bool flicker_only) { ++(flicker_only ? g_ver_flick : g_ver_all); }

void pace_fx() {
    if (g_cells.empty()) return;
    const int max_sets = g_sync_load ? 1 << 30 : 40;  // ~40 instance updates per frame: about 0.2-0.4 ms
    int sets = 0;
    for (size_t n = 0, N = std::min<size_t>(g_cells.size(), g_sync_load ? g_cells.size() : 8192); n < N && sets < max_sets; ++n) {
        Cell& c = g_cells[g_fx_cursor++ % g_cells.size()];
        if (!c.alive || !c.inst || c.cur < 0) continue;
        if (c.ver_all == g_ver_all && (c.ver_flick == g_ver_flick || !c.flick[c.cur])) continue;
        if (!c.pose_ok) { c.pose = cell_pose(c); c.pose_ok = true; }
        XPLMInstanceSetPositionDouble(c.inst, &c.pose, g_fx);
        c.ver_all = g_ver_all;
        c.ver_flick = g_ver_flick;
        ++sets;
    }
}

// Share of lamps on from the sun's elevation (or X-Plane's own street-light switch, if it is further along,
// e.g. under heavy overcast), in steps of one group. Instances get the new value only when a step changes.
bool g_fade_low = false;  // user option: thin our lights out near the ground so runway lights stand out
XPLMDataRef dr_agl = nullptr;
constexpr double kFadeTopM = 457.0, kFadeKeep = 0.3;  // full below 1,500 ft AGL fades to 30 % at the ground

void update_dusk() {
    double pitch = XPLMGetDataf(dr_sun);
    double f = std::clamp((kDuskStartDeg - pitch) / (kDuskStartDeg - kDuskFullDeg), 0.0, 1.0);
    if (dr_xp_lights) f = std::max(f, (double)XPLMGetDataf(dr_xp_lights));
    if (g_fade_low && dr_agl) f *= std::clamp(kFadeKeep + (1.0 - kFadeKeep) * XPLMGetDataf(dr_agl) / kFadeTopM, kFadeKeep, 1.0);
    float q = (float)(std::floor(f * spike::kDuskGroups + 1e-6) / spike::kDuskGroups);
    if (q == g_dusk) return;
    log("stream: dusk: sun at %.1f deg, %.0f%% of lamps on", pitch, q * 100.0);
    g_dusk = q;
    push_fx(false);
}

// Late night and failing-lamp cycles. Values change in steps, and instances are only told on a change:
// night twice a day (all instances), flicker every 2 s (only instances whose object holds a flickering lamp).
void update_night_and_flicker() {
    double h = XPLMGetDataf(dr_local_time) / 3600.0;
    float night = (h >= kNightStartH && h < kNightEndH) ? 1.0f : 0.0f;
    if (night != g_fx[1]) {
        log("stream: %s (local %.2f h)", night > 0 ? "late night: part-night lamps off, LED lamps dimmed where that is the practice" : "late night over", h);
        g_fx[1] = night;
        push_fx(false);
    }
    double t = XPLMGetDataf(dr_run_time) / kFlickerCycleS;
    float v = (float)(std::floor((t - std::floor(t)) * 20.0) / 20.0);
    if (v != g_fx[2]) {
        g_fx[2] = v;
        push_fx(true);
    }
}

// ---- per frame ----------------------------------------------------------------------------------
}  // namespace
void preload();
namespace {
void settings_tick();
void update_tick();
float loop_cb(float, float, int, void*) {
    double t_start = qpc_us();
    ++g_frame;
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

    static bool announced = false;
    if (g_scenery_ready && !announced) {
        announced = true;
        log("stream: %zu scenery packs, %zu library entries. %s", g_packs.size(), g_lib.size(), g_pack_note.c_str());
    }
    if (g_scenery_ready) {
        if (g_preload_pending) preload();
        // X-Plane can load the scenery with the aircraft at the airport and then place it on an approach.
        // If it moved over 3 km within 30 s of the preload, preload once more where it is now.
        if (!g_pre_redone && t_start - g_pre_t < 30e6) {
            double la, lo, al;
            XPLMLocalToWorld(XPLMGetDatad(dr_px), XPLMGetDatad(dr_py), XPLMGetDatad(dr_pz), &la, &lo, &al);
            double dn = (la - g_pre_lat) * 111000.0, de = (lo - g_pre_lon) * 111000.0 * std::cos(la * geo::kDeg);
            if (dn * dn + de * de > 3000.0 * 3000.0) {
                g_pre_redone = true;
                log("stream: aircraft moved %.0f km after the preload; preloading again", std::sqrt(dn * dn + de * de) / 1000);
                preload();
            }
        }
        double vx = XPLMGetDataf(dr_vx), vy = XPLMGetDataf(dr_vy), vz = XPLMGetDataf(dr_vz);
        // Right after a load the camera can still sit at X-Plane's old spot (lat 0, lon 0) for a few frames,
        // which would throw away everything just preloaded. A camera over 50 km from the aircraft is not trusted.
        double px = XPLMGetDatad(dr_px), py = XPLMGetDatad(dr_py), pz = XPLMGetDatad(dr_pz);
        if ((vx - px) * (vx - px) + (vy - py) * (vy - py) + (vz - pz) * (vz - pz) > 50000.0 * 50000.0) { vx = px; vy = py; vz = pz; }
        g_cx = vx; g_cy = vy; g_cz = vz;
        XPLMLocalToWorld(vx, vy, vz, &g_cam_lat, &g_cam_lon, &g_cam_alt);
        check_origin();
        double a = qpc_us();
        if (t_start - g_last_tile_update > 1e6) {
            g_last_tile_update = t_start;
            update_tiles();
        }
        double b = qpc_us(); step_time(S_TILES, b - a);
        process_done();
        setup_tiles();
        update_dusk();
        update_night_and_flicker();
        pace_fx();
        a = qpc_us(); step_time(S_DONE, a - b);
        probe_tiles();
        b = qpc_us(); step_time(S_PROBE, b - a);
        select_lamps();
    }
    settings_tick();
    update_tick();

    s.plugin_us = (float)(qpc_us() - t_start);
    if (g_bench.running) bench_frame(s, t_start);
    if (s.frame_ms > 0) g_win.push_back(s);
    static double last_log = qpc_us();
    if (qpc_us() - last_log > 10e6 && !g_win.empty()) {
        last_log = qpc_us();
        size_t lv[kNumLevels] = {}, il[kNumLevels] = {};
        size_t held = held_lights(lv, il);
        int ready = 0, empty = 0, busy = 0;
        for (auto& [k, t] : g_tiles) (t.state == T_READY ? ready : t.state == T_EMPTY ? empty : busy)++;
        size_t queued;
        {
            std::lock_guard<std::mutex> lk(g_mx);
            queued = g_jobs.size();
        }
        size_t src_bytes = 0;
        for (auto& c : g_cells)
            if (c.alive && c.src) src_bytes += c.src->size() * sizeof(spike::LodLight);
        std::string bydepth;
        for (int d = 0; d < kNumLevels; ++d)
            if (il[d]) { char t[48]; std::snprintf(t, sizeof t, " %d:%zu/%zu", d, lv[d], il[d]); bydepth += t; }
        log("stream: %s | radius %.0f km at %.0f m | tiles %d ready, %d no lamps, %d building | lamp data in RAM %.0f MB | %zu lights held "
            "(depth:lights/instances%s) | jobs queued %zu, files written %zu, loads %zu, unloads %zu, swaps %zu",
            summarize(g_on ? "ON" : "OFF", g_win).c_str(), g_radius / 1000, g_cam_alt, ready, empty, busy, src_bytes / 1048576.0, held, bydepth.c_str(), queued,
            g_writes_done, g_loads_done, g_unloads, g_swaps);
        double n = (double)g_win.size();
        log("stream: plugin time per frame avg/max us: tiles %.0f/%.0f, results %.0f/%.0f, probes %.0f/%.0f, walk %.0f/%.0f, loads %.0f/%.0f, unloads %.0f/%.0f | "
            "origin resets %zu, cells %zu",
            g_step_sum[0] / n, g_step_max[0], g_step_sum[1] / n, g_step_max[1], g_step_sum[2] / n, g_step_max[2], g_step_sum[3] / n, g_step_max[3],
            g_step_sum[4] / n, g_step_max[4], g_step_sum[5] / n, g_step_max[5], g_origin_resets, g_cells.size() - g_free_cells.size());
        for (int k = 0; k < kSteps; ++k) g_step_sum[k] = g_step_max[k] = 0;
        g_origin_resets = 0;
        g_win.clear();
    }
    return -1.0f;
}

// ---- settings: sliders, presets, import / export ------------------------------------------------
// Everything the user can tune. Lights are placed and written by background workers, so changes to what
// is placed (amounts, roads between towns) or to the brightness reload the lamps; distance and the ground
// fade act at once.
struct Settings {
    lamps::PlaceOptions opt;
    float bright = 1.0f;  // 0.25-2: intensity, which is also the dot size in X-Plane
    int range_km = 0;     // 0: to the horizon
    bool fade = false;
};
Settings g_set;
bool g_update_check = true;  // look on GitHub for a newer version at start (Settings window; not part of presets)
std::string g_skip_ver;      // "Skip this version" in the update notice

enum { M_ON = 1, M_OFF, M_BENCH, M_ABOUT, M_SETTINGS, M_UPDATE };
XPLMCommandRef g_cmd_toggle = nullptr, g_cmd_fade = nullptr, g_cmd_settings = nullptr;

std::string settings_to_text(const Settings& s, const std::string& name) {
    char b[512];
    std::snprintf(b, sizeof b,
                  "LumenGrid preset: %s\nbrightness %.2f\nrange_km %d\ntraffic %.2f\nhouses %.2f\nextras %.2f\nmotorway %d\ncountry %d\nfade_low %d\n",
                  name.c_str(), s.bright, s.range_km, s.opt.traffic, s.opt.houses, s.opt.extras, s.opt.motorway, s.opt.country, s.fade ? 1 : 0);
    return b;
}
// Tolerant reader: unknown or missing lines keep their defaults, values are clamped. Returns false when
// nothing in the text looks like LumenGrid settings.
bool settings_from_text(const std::string& text, Settings& out) {
    Settings s = out;
    int got = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? text.size() : e + 1;
        char key[32];
        float v;
        if (std::sscanf(line.c_str(), " %31s %f", key, &v) != 2) continue;
        std::string k = key;
        ++got;
        if (k == "brightness") s.bright = std::clamp(v, 0.25f, 2.0f);
        else if (k == "size") s.bright = v < 0.5f ? 0.5f : v < 1.5f ? 1.0f : 1.6f;  // 1.1.1 test builds: 0/1/2
        else if (k == "range_km") s.range_km = std::clamp((int)std::lround(v), 0, 650);
        else if (k == "traffic") s.opt.traffic = std::clamp(v, 0.0f, 2.0f);
        else if (k == "houses") s.opt.houses = std::clamp(v, 0.0f, 2.0f);
        else if (k == "extras") s.opt.extras = std::clamp(v, 0.0f, 2.0f);
        else if (k == "motorway") s.opt.motorway = (int8_t)std::clamp((int)std::lround(v), -1, 1);
        else if (k == "country") s.opt.country = (int8_t)std::clamp((int)std::lround(v), -1, 1);
        else if (k == "fade_low") s.fade = v != 0;
        else --got;
    }
    if (!got) return false;
    out = s;
    return true;
}

std::string prefs_path() { return g_dir + "LumenGrid_prefs.txt"; }
std::string presets_dir() { return g_dir + "presets\\"; }
bool read_file(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    out.assign(buf, n);
    return true;
}
bool write_file(const std::string& path, const std::string& text) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fwrite(text.data(), 1, text.size(), f);
    return std::fclose(f) == 0;
}
void save_prefs() {
    write_file(prefs_path(), settings_to_text(g_set, "current") + "update_check " + (g_update_check ? "1" : "0") + "\nskip_version " +
                                 (g_skip_ver.empty() ? "-" : g_skip_ver) + "\n");
}
void load_prefs() {
    std::string t;
    if (read_file(prefs_path(), t)) {
        settings_from_text(t, g_set);
        size_t p = t.find("update_check ");
        if (p != std::string::npos) g_update_check = t.compare(p + 13, 1, "0") != 0;
        p = t.find("skip_version ");
        if (p != std::string::npos) {
            size_t e = t.find_first_of("\r\n", p + 13);
            g_skip_ver = t.substr(p + 13, e == std::string::npos ? std::string::npos : e - p - 13);
            if (g_skip_ver == "-") g_skip_ver.clear();
        }
    }
    g_fade_low = g_set.fade;
    g_opt = g_set.opt;
    g_cd_scale = g_set.bright;
    g_range_km = g_set.range_km;
}

void sync_settings_ui();
void apply_settings(const Settings& s) {
    const bool reload = !(s.opt == g_set.opt) || std::fabs(s.bright - g_set.bright) > 1e-3f;
    g_set = s;
    g_fade_low = s.fade;
    g_range_km = s.range_km;
    g_last_tile_update = 0;  // new distance takes effect on the next frame
    if (reload) {
        const bool placed = !(s.opt == g_opt);
        g_opt = s.opt;
        g_cd_scale = s.bright;
        if (placed) reload_all_tiles();  // what is placed changed: read the roads again
        else refresh_light_files();      // brightness only: rewrite and swap in place, nothing goes dark
    }
    save_prefs();
    log("stream: settings: brightness %.0f%%, distance %s%d km, traffic %.0f%%, houses %.0f%%, car parks %.0f%%, motorways %d, roads %d, fade %d",
        s.bright * 100, s.range_km ? "" : "horizon ", s.range_km, s.opt.traffic * 100, s.opt.houses * 100, s.opt.extras * 100, s.opt.motorway,
        s.opt.country, s.fade ? 1 : 0);
}
void set_fade(bool on) {
    Settings s = g_set;
    s.fade = on;
    apply_settings(s);
    sync_settings_ui();
}

// Presets: a few built in, plus every .txt in LumenGrid\presets (shared presets are dropped in there).
struct Preset { std::string name; Settings s; bool user = false; };
std::vector<Preset> g_presets;
int g_preset_i = 0;
void scan_presets() {
    std::string keep = g_presets.empty() ? "" : g_presets[g_preset_i].name;
    g_presets.clear();
    Settings d;
    g_presets.push_back({"Default (auto by region)", d});
    { Settings s = d; s.bright = 0.5f; g_presets.push_back({"Sharp small dots", s}); }
    { Settings s = d; s.opt.motorway = 0; s.opt.country = 0; g_presets.push_back({"Dark between towns everywhere", s}); }
    { Settings s = d; s.range_km = 100; s.opt.traffic = 0.5f; s.opt.houses = 0.5f; s.opt.extras = 0.5f; g_presets.push_back({"Performance", s}); }
    { Settings s = d; s.range_km = 50; s.opt.traffic = 0; s.opt.houses = 0; s.opt.extras = 0; g_presets.push_back({"Low-end PC", s}); }
    { Settings s = d; s.bright = 1.5f; s.opt.traffic = 1.5f; s.opt.houses = 1.5f; s.opt.extras = 1.5f; g_presets.push_back({"Bright busy city", s}); }
    CreateDirectoryA(presets_dir().c_str(), nullptr);
    std::vector<Preset> user;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((presets_dir() + "*.txt").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string fn = fd.cFileName, t;
            Preset p{fn.substr(0, fn.size() - 4), Settings{}, true};
            if (read_file(presets_dir() + fn, t) && settings_from_text(t, p.s)) user.push_back(p);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(user.begin(), user.end(), [](const Preset& a, const Preset& b) { return a.name < b.name; });
    for (auto& p : user) g_presets.push_back(p);
    g_preset_i = 0;
    for (size_t i = 0; i < g_presets.size(); ++i)
        if (g_presets[i].name == keep) g_preset_i = (int)i;
}

bool clipboard_set(const std::string& text) {
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
    bool ok = false;
    if (m) {
        std::memcpy(GlobalLock(m), text.c_str(), text.size() + 1);
        GlobalUnlock(m);
        ok = SetClipboardData(CF_TEXT, m) != nullptr;
        if (!ok) GlobalFree(m);
    }
    CloseClipboard();
    return ok;
}
bool clipboard_get(std::string& out) {
    if (!OpenClipboard(nullptr)) return false;
    bool ok = false;
    if (HANDLE m = GetClipboardData(CF_TEXT)) {
        if (const char* p = (const char*)GlobalLock(m)) {
            out.assign(p, strnlen(p, 8192));
            ok = true;
            GlobalUnlock(m);
        }
    }
    CloseClipboard();
    return ok;
}

// The window: X-Plane's standard widgets. Sliders work in whole steps (percent / km).
XPWidgetID g_swin = nullptr, g_status = nullptr, g_preset_name = nullptr, g_save_name = nullptr;
XPWidgetID g_sl_bright, g_sl_range, g_sl_traffic, g_sl_houses, g_sl_extras, g_v_bright, g_v_range, g_v_traffic, g_v_houses, g_v_extras;
XPWidgetID g_cb_update = nullptr;
XPWidgetID g_rb_mw[3], g_rb_cr[3], g_cb_fade, g_bt_apply, g_bt_prev, g_bt_next, g_bt_load, g_bt_save, g_bt_copy, g_bt_paste, g_bt_folder, g_bt_rescan;
Settings g_ui;  // what the window shows; applied on its own ~1 s after the last change (distance and fade at once)
double g_ui_changed_at = 0;
constexpr int kRangeHorizon = 400;  // slider end: "to the horizon"

void set_status(const char* msg) { if (g_status) XPSetWidgetDescriptor(g_status, msg); }
bool ui_pending() { return !(g_ui.opt == g_set.opt) || std::fabs(g_ui.bright - g_set.bright) > 1e-3f; }
void ui_values() {
    char b[64];
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.bright * 100); XPSetWidgetDescriptor(g_v_bright, b);
    if (g_ui.range_km) std::snprintf(b, sizeof b, "%d km", g_ui.range_km); else std::snprintf(b, sizeof b, "horizon");
    XPSetWidgetDescriptor(g_v_range, b);
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.opt.traffic * 100); XPSetWidgetDescriptor(g_v_traffic, b);
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.opt.houses * 100); XPSetWidgetDescriptor(g_v_houses, b);
    std::snprintf(b, sizeof b, "%.0f %%", g_ui.opt.extras * 100); XPSetWidgetDescriptor(g_v_extras, b);
    if (!g_presets.empty()) {
        std::string n = g_presets[g_preset_i].name + (g_presets[g_preset_i].user ? "  (yours)" : "");
        XPSetWidgetDescriptor(g_preset_name, n.c_str());
    }
    XPSetWidgetDescriptor(g_bt_apply, ui_pending() ? "Applying in a moment..." : "All changes applied.");
}
void sync_settings_ui() {
    if (!g_swin) return;
    g_ui = g_set;
    XPSetWidgetProperty(g_sl_bright, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.bright * 100));
    XPSetWidgetProperty(g_sl_range, xpProperty_ScrollBarSliderPosition, g_ui.range_km ? g_ui.range_km : kRangeHorizon);
    XPSetWidgetProperty(g_sl_traffic, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.opt.traffic * 100));
    XPSetWidgetProperty(g_sl_houses, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.opt.houses * 100));
    XPSetWidgetProperty(g_sl_extras, xpProperty_ScrollBarSliderPosition, std::lround(g_ui.opt.extras * 100));
    for (int k = 0; k < 3; ++k) {
        XPSetWidgetProperty(g_rb_mw[k], xpProperty_ButtonState, g_ui.opt.motorway == k - 1);
        XPSetWidgetProperty(g_rb_cr[k], xpProperty_ButtonState, g_ui.opt.country == k - 1);
    }
    XPSetWidgetProperty(g_cb_fade, xpProperty_ButtonState, g_ui.fade);
    XPSetWidgetProperty(g_cb_update, xpProperty_ButtonState, g_update_check);
    ui_values();
}

int settings_cb(XPWidgetMessage msg, XPWidgetID, intptr_t p1, intptr_t p2) {
    if (msg == xpMessage_CloseButtonPushed) { XPHideWidget(g_swin); return 1; }
    if (msg == xpMsg_ScrollBarSliderPositionChanged) {
        XPWidgetID w = (XPWidgetID)p1;
        int v = (int)XPGetWidgetProperty(w, xpProperty_ScrollBarSliderPosition, nullptr);
        g_ui_changed_at = qpc_us();
        if (w == g_sl_bright) g_ui.bright = v / 100.0f;
        else if (w == g_sl_traffic) g_ui.opt.traffic = v / 100.0f;
        else if (w == g_sl_houses) g_ui.opt.houses = v / 100.0f;
        else if (w == g_sl_extras) g_ui.opt.extras = v / 100.0f;
        else if (w == g_sl_range) {  // acts at once: only changes how far out lamps are shown
            g_ui.range_km = v >= kRangeHorizon ? 0 : v;
            Settings s = g_set;
            s.range_km = g_ui.range_km;
            g_set.range_km = s.range_km;
            g_range_km = s.range_km;
            g_last_tile_update = 0;
            save_prefs();
        }
        ui_values();
        return 1;
    }
    if (msg == xpMsg_ButtonStateChanged) {
        XPWidgetID w = (XPWidgetID)p1;
        for (int k = 0; k < 3; ++k) {
            if (w == g_rb_mw[k]) g_ui.opt.motorway = (int8_t)(k - 1);
            if (w == g_rb_cr[k]) g_ui.opt.country = (int8_t)(k - 1);
        }
        g_ui_changed_at = qpc_us();
        for (int k = 0; k < 3; ++k) {  // radio groups
            XPSetWidgetProperty(g_rb_mw[k], xpProperty_ButtonState, g_ui.opt.motorway == k - 1);
            XPSetWidgetProperty(g_rb_cr[k], xpProperty_ButtonState, g_ui.opt.country == k - 1);
        }
        if (w == g_cb_update) { g_update_check = p2 != 0; save_prefs(); return 1; }
        if (w == g_cb_fade) { g_ui.fade = p2 != 0; Settings s = g_set; s.fade = g_ui.fade; apply_settings(s); }
        ui_values();
        return 1;
    }
    if (msg != xpMsg_PushButtonPressed) return 0;
    XPWidgetID w = (XPWidgetID)p1;
    if (w == g_bt_prev || w == g_bt_next) {
        int n = (int)g_presets.size();
        g_preset_i = ((g_preset_i + (w == g_bt_next ? 1 : -1)) % n + n) % n;
    } else if (w == g_bt_load) {
        apply_settings(g_presets[g_preset_i].s);
        sync_settings_ui();
        std::string m = "Preset loaded: " + g_presets[g_preset_i].name;
        set_status(m.c_str());
    } else if (w == g_bt_save) {
        char raw[64] = {};
        XPGetWidgetDescriptor(g_save_name, raw, sizeof raw - 1);
        std::string name;
        for (const char* c = raw; *c; ++c)
            if (std::isalnum((unsigned char)*c) || *c == ' ' || *c == '-' || *c == '_') name += *c;
        while (!name.empty() && name.back() == ' ') name.pop_back();
        if (name.empty()) { set_status("Type a name for the preset first."); return 1; }
        Settings s = g_ui;
        s.range_km = g_set.range_km;
        s.fade = g_set.fade;
        CreateDirectoryA(presets_dir().c_str(), nullptr);
        if (write_file(presets_dir() + name + ".txt", settings_to_text(s, name))) {
            scan_presets();
            for (size_t i = 0; i < g_presets.size(); ++i)
                if (g_presets[i].user && g_presets[i].name == name) g_preset_i = (int)i;
            std::string m = "Saved as LumenGrid\\presets\\" + name + ".txt (share that file).";
            set_status(m.c_str());
        } else set_status("Could not save the preset.");
    } else if (w == g_bt_copy) {
        Settings s = g_ui;
        s.range_km = g_set.range_km;
        s.fade = g_set.fade;
        set_status(clipboard_set(settings_to_text(s, "shared")) ? "Settings copied. Paste them in a message to share." : "Could not use the clipboard.");
    } else if (w == g_bt_paste) {
        std::string t;
        Settings s = g_set;
        if (clipboard_get(t) && settings_from_text(t, s)) { apply_settings(s); sync_settings_ui(); set_status("Settings pasted and applied."); }
        else set_status("The clipboard holds no LumenGrid settings.");
    } else if (w == g_bt_folder) {
        CreateDirectoryA(presets_dir().c_str(), nullptr);
        ShellExecuteA(nullptr, "open", presets_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        set_status("Drop shared preset files in this folder, then press Rescan.");
    } else if (w == g_bt_rescan) {
        scan_presets();
        char b[64];
        std::snprintf(b, sizeof b, "%zu presets found.", g_presets.size());
        set_status(b);
    }
    ui_values();
    return 1;
}

// Called every frame: applies the window's changes once the sliders have been still for a moment, so a drag
// does not reload the lamps at every step.
void settings_tick() {
    if (!g_swin || !ui_pending() || qpc_us() - g_ui_changed_at < 1.2e6) return;
    const bool placed = !(g_ui.opt == g_set.opt);
    Settings s = g_ui;
    s.range_km = g_set.range_km;
    s.fade = g_set.fade;
    apply_settings(s);
    set_status(placed ? "Applied: lamps are being placed again, nearest first (a little while)."
                      : "Applied: lights update in a few seconds, nearest first.");
    ui_values();
}

void show_settings() {
    if (!g_swin) {
        int l, t, r, b;
        XPLMGetScreenBoundsGlobal(&l, &t, &r, &b);
        const int W = 520, H = 496, x0 = l + (r - l - W) / 2, y0 = t - (t - b - H) / 2;
        g_swin = XPCreateWidget(x0, y0, x0 + W, y0 - H, 1, "LumenGrid settings", 1, nullptr, xpWidgetClass_MainWindow);
        XPSetWidgetProperty(g_swin, xpProperty_MainWindowHasCloseBoxes, 1);
        XPAddWidgetCallback(g_swin, settings_cb);
        int y = y0 - 34;
        auto caption = [&](int x, int yy, int w, const char* text) { return XPCreateWidget(x, yy, x + w, yy - 18, 1, text, 0, g_swin, xpWidgetClass_Caption); };
        auto slider = [&](const char* label, int lo, int hi, XPWidgetID& sl, XPWidgetID& val) {
            caption(x0 + 14, y, 190, label);
            sl = XPCreateWidget(x0 + 205, y, x0 + 425, y - 18, 1, "", 0, g_swin, xpWidgetClass_ScrollBar);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarType, xpScrollBarTypeSlider);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarMin, lo);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarMax, hi);
            XPSetWidgetProperty(sl, xpProperty_ScrollBarPageAmount, 10);
            val = caption(x0 + 435, y, 75, "");
            y -= 28;
        };
        auto button = [&](int x, int yy, int w, const char* text, int type = xpPushButton, int behavior = xpButtonBehaviorPushButton) {
            XPWidgetID bt = XPCreateWidget(x, yy, x + w, yy - 20, 1, text, 0, g_swin, xpWidgetClass_Button);
            XPSetWidgetProperty(bt, xpProperty_ButtonType, type);
            XPSetWidgetProperty(bt, xpProperty_ButtonBehavior, behavior);
            return bt;
        };
        slider("Brightness / dot size", 25, 200, g_sl_bright, g_v_bright);
        slider("Distance (right = horizon)", 20, kRangeHorizon, g_sl_range, g_v_range);
        slider("Highway traffic", 0, 200, g_sl_traffic, g_v_traffic);
        slider("House lights", 0, 200, g_sl_houses, g_v_houses);
        slider("Car parks and junction masts", 0, 200, g_sl_extras, g_v_extras);
        const char* three[3] = {"Auto (dark in Europe)", "Lit", "Dark"};
        auto radios = [&](const char* label, XPWidgetID* rb) {
            caption(x0 + 14, y, 190, label);
            int x = x0 + 205;
            for (int k = 0; k < 3; ++k) {
                int w = k == 0 ? 160 : 55;
                rb[k] = button(x, y, 18, "", xpRadioButton, xpButtonBehaviorRadioButton);
                caption(x + 20, y, w - 20, three[k]);
                x += w + 10;
            }
            y -= 26;
        };
        radios("Motorways between towns", g_rb_mw);
        radios("Roads between towns", g_rb_cr);
        g_cb_fade = button(x0 + 14, y, 18, "", xpRadioButton, xpButtonBehaviorCheckBox);
        caption(x0 + 36, y, 380, "Fade near the ground (below 1,500 ft, runway lights stand out)");
        y -= 26;
        g_cb_update = button(x0 + 14, y, 18, "", xpRadioButton, xpButtonBehaviorCheckBox);
        caption(x0 + 36, y, 460, "Check for a new version when X-Plane starts (asks GitHub, sends nothing about you)");
        y -= 30;
        g_bt_apply = caption(x0 + 14, y, W - 28, "All changes applied.");
        y -= 34;
        caption(x0 + 14, y, 300, "PRESETS");
        y -= 24;
        g_bt_prev = button(x0 + 14, y, 30, "<");
        g_preset_name = caption(x0 + 52, y, 290, "");
        g_bt_next = button(x0 + 345, y, 30, ">");
        g_bt_load = button(x0 + 385, y, 120, "Load preset");
        y -= 28;
        g_save_name = XPCreateWidget(x0 + 14, y, x0 + 260, y - 20, 1, "My preset", 0, g_swin, xpWidgetClass_TextField);
        XPSetWidgetProperty(g_save_name, xpProperty_MaxCharacters, 40);
        g_bt_save = button(x0 + 270, y, 235, "Save current as preset (export)");
        y -= 28;
        g_bt_copy = button(x0 + 14, y, 240, "Copy settings (to share)");
        g_bt_paste = button(x0 + 265, y, 240, "Paste settings (import)");
        y -= 28;
        g_bt_folder = button(x0 + 14, y, 240, "Open presets folder");
        g_bt_rescan = button(x0 + 265, y, 240, "Rescan presets folder");
        y -= 32;
        g_status = caption(x0 + 14, y, W - 28, "Changes apply on their own. Presets: load, save, copy or paste.");
        scan_presets();
    }
    sync_settings_ui();
    XPShowWidget(g_swin);
    XPBringRootWidgetToFront(g_swin);
}

constexpr const char* kVersion = "1.1.1";

// ---- About window: plain text in an X-Plane floating window ---------------------------------------
XPLMWindowID g_about = nullptr;
const char* const kAboutLines[] = {
    "LumenGrid 1.1.1",
    "",
    "Street lights for every city in X-Plane 12, from up close to the horizon.",
    "",
    "LumenGrid reads the roads from the scenery you already have and places",
    "street lamps along them, worldwide. X-Plane's own lamps stay up close,",
    "with their road lighting and glow; LumenGrid takes over where they fade.",
    "",
    "- Real regional mix of orange sodium and white LED lamps",
    "- Lamps switch on gradually at dusk",
    "- Late at night some streets go dark or dim, where that is the practice",
    "- A few failing lamps flicker, a few are burned out",
    "- Far traffic on motorways and main roads, car parks, motorway junctions",
    "- Lamps and house light in built-up areas, the countryside stays dark",
    "- Traffic and house light thin out late at night",
    "- Plugins > LumenGrid > Settings: brightness, distance, traffic, houses,",
    "  roads between towns (Auto: dark in Europe), presets, import / export",
    "- Tells you when a new version is out (Settings: on/off)",
    "- Optional fade near the ground; commands lumengrid/toggle, fade_low_toggle",
    "- Lamps load during the loading screen, so flights start fully lit",
    "- Far lamps are merged and streamed on background threads to keep it light",
    "",
    "Built and optimized by Claude (Anthropic).",
    "Tested by saantiqz.",
};
constexpr int kAboutW = 560, kAboutLineH = 16;

void about_draw(XPLMWindowID w, void*) {
    int l, t, r, b;
    XPLMGetWindowGeometry(w, &l, &t, &r, &b);
    float white[] = {1.0f, 1.0f, 1.0f}, gold[] = {1.0f, 0.82f, 0.45f};
    int y = t - 20;
    for (size_t i = 0; i < sizeof kAboutLines / sizeof kAboutLines[0]; ++i, y -= kAboutLineH) {
        bool head = i == 0 || std::strncmp(kAboutLines[i], "Built", 5) == 0 || std::strncmp(kAboutLines[i], "Tested", 6) == 0;
        XPLMDrawString(head ? gold : white, l + 14, y, (char*)kAboutLines[i], nullptr, xplmFont_Proportional);
    }
}
int about_mouse(XPLMWindowID, int, int, XPLMMouseStatus, void*) { return 1; }
void about_key(XPLMWindowID, char, XPLMKeyFlags, char, void*, int) {}
XPLMCursorStatus about_cursor(XPLMWindowID, int, int, void*) { return xplm_CursorDefault; }
int about_wheel(XPLMWindowID, int, int, int, int, void*) { return 1; }

void show_about() {
    if (!g_about) {
        int sl, st, sr, sb;
        XPLMGetScreenBoundsGlobal(&sl, &st, &sr, &sb);
        int h = 40 + kAboutLineH * (int)(sizeof kAboutLines / sizeof kAboutLines[0]);
        int left = (sl + sr - kAboutW) / 2, top = (st + sb + h) / 2;
        XPLMCreateWindow_t cw{};
        cw.structSize = sizeof cw;
        cw.left = left; cw.top = top; cw.right = left + kAboutW; cw.bottom = top - h;
        cw.visible = 1;
        cw.drawWindowFunc = about_draw;
        cw.handleMouseClickFunc = about_mouse;
        cw.handleRightClickFunc = about_mouse;
        cw.handleKeyFunc = about_key;
        cw.handleCursorFunc = about_cursor;
        cw.handleMouseWheelFunc = about_wheel;
        cw.decorateAsFloatingWindow = xplm_WindowDecorationRoundRectangle;
        cw.layer = xplm_WindowLayerFloatingWindows;
        g_about = XPLMCreateWindowEx(&cw);
        XPLMSetWindowTitle(g_about, "About LumenGrid");
        XPLMSetWindowPositioningMode(g_about, xplm_WindowPositionFree, -1);
    }
    XPLMSetWindowIsVisible(g_about, 1);
    XPLMBringWindowToFront(g_about);
}


// ---- update check ---------------------------------------------------------------------------------
// Once at start (if on) a background thread asks GitHub for the latest release tag. Nothing about the user is
// sent: a plain HTTPS GET with a generic User-Agent. A newer version shows a small notice once (per version,
// "Skip" remembers it) and renames the menu item into a link to the download page.
constexpr const char* kDownloadUrl = "https://forums.x-plane.org/files/file/103071-lumengrid-street-lights-to-the-horizon-for-every-city/";
std::thread g_upd_thread;
std::mutex g_upd_mx;
std::string g_upd_latest;          // e.g. "1.1.2", empty on failure
std::atomic<int> g_upd_state{0};   // 0 idle, 1 checking, 2 finished (result in g_upd_latest)
bool g_upd_manual = false;         // started from the menu: also say "up to date" / "could not check"
int g_mi_update = -1;
XPWidgetID g_upd_win = nullptr, g_upd_text = nullptr, g_upd_open = nullptr, g_upd_later = nullptr, g_upd_skip = nullptr;

std::string fetch_latest_tag() {
    std::string body;
    HINTERNET ses = WinHttpOpen(L"LumenGrid-update-check", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return "";
    WinHttpSetTimeouts(ses, 4000, 4000, 4000, 4000);
    HINTERNET con = WinHttpConnect(ses, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", L"/repos/saaantiqz/LumenGrid/releases/latest", nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                        : nullptr;
    if (req && WinHttpSendRequest(req, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            char buf[4096];
            DWORD got = 0;
            while (body.size() < 256 * 1024 && WinHttpReadData(req, buf, sizeof buf, &got) && got) body.append(buf, got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    size_t p = body.find("\"tag_name\"");
    if (p == std::string::npos) return "";
    p = body.find('"', body.find(':', p) + 1);
    size_t e = p == std::string::npos ? p : body.find('"', p + 1);
    if (e == std::string::npos) return "";
    std::string tag = body.substr(p + 1, e - p - 1);
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    for (char c : tag)
        if (!std::isdigit((unsigned char)c) && c != '.') return "";
    return tag;
}
// a < b, comparing dotted numbers ("1.1.10" > "1.1.9")
bool version_less(const std::string& a, const std::string& b) {
    int x[3] = {}, y[3] = {};
    std::sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    std::sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i];
    return false;
}
void start_update_check(bool manual) {
    if (g_upd_state == 1) return;
    if (g_upd_thread.joinable()) g_upd_thread.join();
    g_upd_manual = manual;
    g_upd_state = 1;
    g_upd_thread = std::thread([] {
        std::string t = fetch_latest_tag();
        { std::lock_guard<std::mutex> lk(g_upd_mx); g_upd_latest = t; }
        g_upd_state = 2;
    });
}

int update_cb(XPWidgetMessage msg, XPWidgetID, intptr_t p1, intptr_t) {
    if (msg == xpMessage_CloseButtonPushed) { XPHideWidget(g_upd_win); return 1; }
    if (msg != xpMsg_PushButtonPressed) return 0;
    XPWidgetID w = (XPWidgetID)p1;
    if (w == g_upd_open) ShellExecuteA(nullptr, "open", kDownloadUrl, nullptr, nullptr, SW_SHOWNORMAL);
    if (w == g_upd_skip) { std::lock_guard<std::mutex> lk(g_upd_mx); g_skip_ver = g_upd_latest; save_prefs(); }
    XPHideWidget(g_upd_win);
    return 1;
}
void show_update_notice(const std::string& text, bool offer) {
    if (!g_upd_win) {
        int l, t, r, b;
        XPLMGetScreenBoundsGlobal(&l, &t, &r, &b);
        const int W = 470, H = 110, x0 = l + (r - l - W) / 2, y0 = t - 120;
        g_upd_win = XPCreateWidget(x0, y0, x0 + W, y0 - H, 1, "LumenGrid update", 1, nullptr, xpWidgetClass_MainWindow);
        XPSetWidgetProperty(g_upd_win, xpProperty_MainWindowHasCloseBoxes, 1);
        XPAddWidgetCallback(g_upd_win, update_cb);
        g_upd_text = XPCreateWidget(x0 + 14, y0 - 34, x0 + W - 14, y0 - 52, 1, "", 0, g_upd_win, xpWidgetClass_Caption);
        auto bt = [&](int x, int w, const char* name) {
            XPWidgetID id = XPCreateWidget(x, y0 - 70, x + w, y0 - 90, 1, name, 0, g_upd_win, xpWidgetClass_Button);
            XPSetWidgetProperty(id, xpProperty_ButtonType, xpPushButton);
            return id;
        };
        g_upd_open = bt(x0 + 14, 170, "Open download page");
        g_upd_later = bt(x0 + 194, 120, "Later");
        g_upd_skip = bt(x0 + 324, 132, "Skip this version");
    }
    XPSetWidgetDescriptor(g_upd_text, text.c_str());
    if (offer) { XPShowWidget(g_upd_open); XPShowWidget(g_upd_skip); XPSetWidgetDescriptor(g_upd_later, "Later"); }
    else { XPHideWidget(g_upd_open); XPHideWidget(g_upd_skip); XPSetWidgetDescriptor(g_upd_later, "OK"); }
    XPShowWidget(g_upd_win);
    XPBringRootWidgetToFront(g_upd_win);
}
// Every frame: picks up a finished check on the main thread (widgets and menus are main-thread only).
void update_tick() {
    if (g_upd_state != 2) return;
    g_upd_state = 0;
    std::string latest;
    { std::lock_guard<std::mutex> lk(g_upd_mx); latest = g_upd_latest; }
    if (latest.empty()) {
        log("stream: update check: could not reach GitHub");
        if (g_upd_manual) show_update_notice("Could not check for updates (no connection to GitHub).", false);
        return;
    }
    const bool newer = version_less(kVersion, latest);
    log("stream: update check: latest %s, this is %s%s", latest.c_str(), kVersion, newer ? " - update available" : "");
    if (!newer) {
        if (g_upd_manual) show_update_notice(std::string("You have the latest version (") + kVersion + ").", false);
        return;
    }
    std::string item = "Update available: " + latest + " (open download page)";
    if (g_mi_update >= 0) XPLMSetMenuItemName(g_menu, g_mi_update, item.c_str(), 0);
    if (g_upd_manual || latest != g_skip_ver)
        show_update_notice("LumenGrid " + latest + " is out (you have " + kVersion + "). Replace the LumenGrid folder to update.", true);
}

void menu_cb(void*, void* item) {
    switch ((intptr_t)item) {
        case M_ON: g_bench.running = false; set_on(true); break;
        case M_OFF: g_bench.running = false; set_on(false); break;
        case M_BENCH:
            g_bench = Bench{};
            g_bench.running = true;
            g_bench.t0 = qpc_us();
            set_on(kBenchOn[0]);
            log("stream: benchmark started: 3 rounds of OFF, ON - 12 s each. Hands off for 75 seconds.");
            break;
        case M_ABOUT: show_about(); break;
        case M_SETTINGS: show_settings(); break;
        case M_UPDATE: {
            bool known;
            { std::lock_guard<std::mutex> lk(g_upd_mx); known = !g_upd_latest.empty() && version_less(kVersion, g_upd_latest); }
            if (known) ShellExecuteA(nullptr, "open", kDownloadUrl, nullptr, nullptr, SW_SHOWNORMAL);
            else start_update_check(true);
            break;
        }
    }
}

// Bindable commands (Settings > Keyboard / Joystick): lumengrid/toggle and lumengrid/fade_low_toggle.
int cmd_cb(XPLMCommandRef cmd, XPLMCommandPhase phase, void*) {
    if (phase != xplm_CommandBegin) return 0;
    if (cmd == g_cmd_toggle) { g_bench.running = false; set_on(!g_on); }
    else if (cmd == g_cmd_fade) set_fade(!g_fade_low);
    else if (cmd == g_cmd_settings) show_settings();
    return 0;
}

}  // namespace

PLUGIN_API int XPluginStart(char* name, char* sig, char* desc) {
    std::strcpy(name, "LumenGrid");
    std::strcpy(sig, "claude.lumengrid");
    std::strcpy(desc, "LumenGrid: street lamps on the real roads of every city, from up close to the horizon. Built and optimized by Claude.");
    XPLMEnableFeature("XPLM_USE_NATIVE_PATHS", 1);
    log_banner("LumenGrid (street lamps to the horizon)", kVersion);

    char path[512];
    XPLMGetPluginInfo(XPLMGetMyID(), nullptr, path, nullptr, nullptr);
    g_dir = path;
    for (int i = 0; i < 2; ++i) g_dir = g_dir.substr(0, g_dir.find_last_of("\\/"));
    g_dir += "\\";
    g_gen_dir = g_dir + "generated\\";
    {
        // Path X-Plane loads objects by: relative to its own folder, whatever this plugin's folder is called.
        std::string folder = g_dir.substr(0, g_dir.size() - 1);
        folder = folder.substr(folder.find_last_of("\\/") + 1);
        g_rel_gen = "Resources/plugins/" + folder + "/generated/";
    }
    char sys[512];
    XPLMGetSystemPath(sys);
    g_xp_root = sys;

    dr_zulu = XPLMFindDataRef("sim/time/zulu_time_sec");
    dr_gpu = XPLMFindDataRef("sim/time/gpu_time_per_frame_sec_approx");
    dr_vx = XPLMFindDataRef("sim/graphics/view/view_x");
    dr_px = XPLMFindDataRef("sim/flightmodel/position/local_x");
    dr_py = XPLMFindDataRef("sim/flightmodel/position/local_y");
    dr_pz = XPLMFindDataRef("sim/flightmodel/position/local_z");
    dr_vy = XPLMFindDataRef("sim/graphics/view/view_y");
    dr_vz = XPLMFindDataRef("sim/graphics/view/view_z");
    dr_sun = XPLMFindDataRef("sim/graphics/scenery/sun_pitch_degrees");
    dr_xp_lights = XPLMFindDataRef("sim/graphics/scenery/percent_lights_on");
    // Our objects animate on this dataref: it must exist before any of them loads.
    auto reg = [](const char* name, intptr_t i) {
        return XPLMRegisterDataAccessor(name, xplmType_Float, 0, nullptr, nullptr, fx_get, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                        nullptr, (void*)i, nullptr);
    };
    dr_dusk_own = reg(kDuskDataref, 0);
    dr_night_own = reg(kNightDataref, 1);
    dr_flicker_own = reg(kFlickerDataref, 2);
    dr_local_time = XPLMFindDataRef("sim/time/local_time_sec");
    dr_agl = XPLMFindDataRef("sim/flightmodel/position/y_agl");
    dr_run_time = XPLMFindDataRef("sim/time/total_running_time_sec");
    dr_lat_ref = XPLMFindDataRef("sim/flightmodel/position/lat_ref");
    dr_lon_ref = XPLMFindDataRef("sim/flightmodel/position/lon_ref");
    if (!dr_px || !dr_py || !dr_pz || !dr_zulu || !dr_gpu || !dr_vx || !dr_vy || !dr_vz || !dr_lat_ref || !dr_lon_ref || !dr_sun || !dr_local_time || !dr_run_time) {
        log("stream: required dataref missing, not starting");
        return 0;
    }

    // Our own scratch folder: start clean (files from earlier versions and sessions).
    CreateDirectoryA(g_gen_dir.c_str(), nullptr);
    {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((g_gen_dir + "*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                std::string n = fd.cFileName;
                if (n == "." || n == "..") continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_dir(g_gen_dir + n);
                else if (n.size() > 4 && n.substr(n.size() - 4) == ".obj") DeleteFileA((g_gen_dir + n).c_str());
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        double q0 = qpc_us();
        unsigned long long c0 = __rdtsc();
        Sleep(200);
        g_tsc_hz = (double)(__rdtsc() - c0) / ((qpc_us() - q0) / 1e6);
    }).detach();

    g_probe = XPLMCreateProbe(xplm_ProbeY);
    g_cells.reserve(1 << 16);

    int top = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "LumenGrid", nullptr, 0);
    g_menu = XPLMCreateMenu("LumenGrid", XPLMFindPluginsMenu(), top, menu_cb, nullptr);
    g_mi_on = XPLMAppendMenuItem(g_menu, "Lamps: ON", (void*)M_ON, 0);
    g_mi_off = XPLMAppendMenuItem(g_menu, "Lamps: OFF", (void*)M_OFF, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Settings and presets...", (void*)M_SETTINGS, 0);
    load_prefs();
    g_cmd_toggle = XPLMCreateCommand("lumengrid/toggle", "LumenGrid: lamps on/off");
    g_cmd_fade = XPLMCreateCommand("lumengrid/fade_low_toggle", "LumenGrid: fade near the ground on/off");
    XPLMRegisterCommandHandler(g_cmd_toggle, cmd_cb, 1, nullptr);
    XPLMRegisterCommandHandler(g_cmd_fade, cmd_cb, 1, nullptr);
    g_cmd_settings = XPLMCreateCommand("lumengrid/settings", "LumenGrid: open settings");
    XPLMRegisterCommandHandler(g_cmd_settings, cmd_cb, 1, nullptr);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Run benchmark (75 s, hands off)", (void*)M_BENCH, 0);
    g_mi_update = XPLMAppendMenuItem(g_menu, "Check for updates", (void*)M_UPDATE, 0);
    XPLMAppendMenuSeparator(g_menu);
    {
        char about[96];
        std::snprintf(about, sizeof about, "About LumenGrid %s", kVersion);
        XPLMAppendMenuItem(g_menu, about, (void*)M_ABOUT, 0);
    }
    XPLMCheckMenuItem(g_menu, g_mi_on, xplm_Menu_Checked);

    g_workers.emplace_back(worker_main, 0);
    g_workers.emplace_back(worker_main, 1);
    if (g_update_check) start_update_check(false);
    log("stream: started - lamps stream in around the aircraft, nearest first");

    XPLMCreateFlightLoop_t fl{sizeof(XPLMCreateFlightLoop_t), xplm_FlightLoop_Phase_BeforeFlightModel, loop_cb, nullptr};
    g_loop = XPLMCreateFlightLoop(&fl);
    XPLMScheduleFlightLoop(g_loop, -1.0f, 1);
    return 1;
}

PLUGIN_API void XPluginStop() {
    if (g_about) { XPLMDestroyWindow(g_about); g_about = nullptr; }
    if (g_cmd_toggle) XPLMUnregisterCommandHandler(g_cmd_toggle, cmd_cb, 1, nullptr);
    if (g_cmd_fade) XPLMUnregisterCommandHandler(g_cmd_fade, cmd_cb, 1, nullptr);
    if (g_cmd_settings) XPLMUnregisterCommandHandler(g_cmd_settings, cmd_cb, 1, nullptr);
    if (g_swin) { XPDestroyWidget(g_swin, 1); g_swin = nullptr; }
    {
        std::lock_guard<std::mutex> lk(g_mx);
        g_quit = true;
        g_jobs.clear();
    }
    g_cv.notify_all();
    if (g_upd_thread.joinable()) g_upd_thread.join();  // at most a few seconds (request timeouts)
    if (g_upd_win) { XPDestroyWidget(g_upd_win, 1); g_upd_win = nullptr; }
    for (auto& t : g_workers)
        if (t.joinable()) t.join();
    if (!g_csv.empty()) dump_csv();
    for (size_t i = 0; i < g_cells.size(); ++i) {
        Cell& c = g_cells[i];
        if (c.inst) XPLMDestroyInstance(c.inst);
        for (auto& o : c.obj)
            if (o) XPLMUnloadObject(o);
        c.alive = false;  // late load callbacks unload their object
    }
    if (g_loop) XPLMDestroyFlightLoop(g_loop);
    if (g_probe) XPLMDestroyProbe(g_probe);
    if (g_menu) XPLMDestroyMenu(g_menu);
    for (XPLMDataRef d : {dr_dusk_own, dr_night_own, dr_flicker_own})
        if (d) XPLMUnregisterDataAccessor(d);
    if (g_main_thread) CloseHandle(g_main_thread);
}

PLUGIN_API int XPluginEnable() { return 1; }
PLUGIN_API void XPluginDisable() { destroy_all_instances(); }
// Preload: when X-Plane has loaded the scenery for a new flight (or a move), it is still showing its loading
// screen. Building the lamps around the camera right there makes that screen last longer, but the flight
// starts with every lamp out to the horizon already in place. Gives up after kPreloadMaxS and lets the normal
// background streaming finish. Each pass is the same work the frame loop does, minus the time slicing.
constexpr double kPreloadMaxS = 120.0;
void preload() {
    g_preload_pending = false;
    if (qpc_us() - g_pre_t > 30e6) g_pre_redone = false;  // a new load, not the follow-up of the last one
    if (!g_on || !g_loop) return;
    double t0 = qpc_us();
    auto secs = [&] { return (qpc_us() - t0) / 1e6; };
    while (!g_scenery_ready && secs() < 30) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (!g_scenery_ready) { log("stream: preload skipped: scenery index not ready"); return; }
    g_sync_load = true;
    size_t loads0 = g_loads_done;
    int calm = 0, passes = 0;
    while (secs() < kPreloadMaxS) {
        ++passes;
        g_cx = XPLMGetDatad(dr_px); g_cy = XPLMGetDatad(dr_py); g_cz = XPLMGetDatad(dr_pz);
        XPLMLocalToWorld(g_cx, g_cy, g_cz, &g_cam_lat, &g_cam_lon, &g_cam_alt);
        g_cam_alt = std::max(g_cam_alt, 1500.0);  // load out to an approach's horizon, not just the ramp's
        check_origin();
        update_tiles();
        process_done();
        setup_tiles();
        update_dusk();
        update_night_and_flicker();
        probe_tiles();
        size_t swaps0 = g_swaps;
        select_lamps();
        ++g_frame;
        bool busy = !g_load_reqs.empty() || g_swaps != swaps0;
        for (auto& [k, t] : g_tiles)
            if (t.state != T_READY && t.state != T_EMPTY) { busy = true; break; }
        if (!busy)
            for (auto& c : g_cells)
                if (c.alive && std::find(std::begin(c.fstate), std::end(c.fstate), 1) != std::end(c.fstate)) { busy = true; break; }
        calm = busy ? 0 : calm + 1;
        if (calm >= 3) break;
        if (!busy || g_load_reqs.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    g_sync_load = false;
    g_pre_lat = g_cam_lat; g_pre_lon = g_cam_lon; g_pre_t = qpc_us();
    size_t lv[kNumLevels] = {}, il[kNumLevels] = {};
    size_t held = held_lights(lv, il);
    log("stream: preload at %.3f %.3f, %.0f m: %s in %.1f s (%d passes): %zu tiles, %zu objects loaded, %zu lights shown", g_cam_lat, g_cam_lon, g_cam_alt, calm >= 3 ? "done" : "stopped at the time limit",
        secs(), passes, g_tiles.size(), g_loads_done - loads0, held);
}

PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int msg, void*) {
    if (msg != XPLM_MSG_SCENERY_LOADED) return;
    // Preload where the aircraft is. If X-Plane has not placed it yet (still at 0,0), do it on the first frame.
    double la, lo, al;
    XPLMLocalToWorld(XPLMGetDatad(dr_px), XPLMGetDatad(dr_py), XPLMGetDatad(dr_pz), &la, &lo, &al);
    if (std::abs(la) < 0.01 && std::abs(lo) < 0.01) { g_preload_pending = true; log("stream: preload waits for the aircraft to be placed"); }
    else preload();
}
