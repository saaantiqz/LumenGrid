// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Host tool: draws what a camera sees at night, the way the plugin and the simulator put it together, so a change
// to the far lights can be judged without X-Plane. Pieces, detail levels, merging and intensities use the plugin's
// own code; the numbers that live in spike_stream.cpp are repeated here and checked against that file at start.
// X-Plane's own lamps (which end at --xp-edge) are drawn from the same lamp data plus a freeway file.
// The brightness model is measured on screenshots with LumenGrid on and off (docs/07). Read-only on the X-Plane folder.
//   view_tool --cache DIR | --root XPLANE   lamps from lamp cache files, or placed from the installed scenery
//             --pose "lat lon alt hdg pitch roll fov" [--size 1920x1080] --out PREFIX
//             [--q 0..3] [--boost A] [--bright B] [--xp-edge KM] [--fwy FILE] [--no-xp] [--no-lg] [--lg-from KM]
//             [--radius KM] [--expo K] [--haze KM] [--csv FILE]
//             [--thin KM] preview of an idea (docs/06), not in the plugin: far lights are real lamps on their roads,
//             fewer with distance (every 2nd, 4th... along the road; KM is where side streets start to thin;
//             --thin-main N: main roads start N times further out)
#include "common/png_write.h"
#include "look_sim.h"
#include "scenery/airports.h"
#include "scenery/scenery.h"
#include "spike/lamp_obj.h"
#include "spike/stream_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace lg;

namespace {
// ---- repeated from spike_stream.cpp (checked in tables_match) --------------------------------------
constexpr int kNumBands = 10, kTreeDepth = 8;
const spike::LodSpec kBands[kNumBands] = {{0, 2500, 0},        {2500, 4000, 14},      {4000, 6500, 22},     {6500, 10000, 35},
                                          {10000, 16000, 56},   {16000, 25000, 88},    {25000, 40000, 200},  {40000, 120000, 320},
                                          {120000, 250000, 700}, {250000, 600000, 1500}};
constexpr float kKindCd[lamps::kNumKinds] = {7500.0f, 19500.0f, 28300.0f, 4500.0f, 1800.0f, 14000.0f, 3500.0f, 26000.0f, 4500.0f, 3400.0f};
constexpr float kXpDefaultBright = 0.8f;
float premerge_for(int depth, double size_m) { return depth == kTreeDepth ? 0.0f : (float)(size_m / 48.0); }
float xp_weight(int depth) { return depth >= kTreeDepth ? 1.0f : depth == kTreeDepth - 1 ? 0.5f : depth == kTreeDepth - 2 ? 0.2f : 0.0f; }
double band_jitter(double lat, double lon) {
    uint32_t h = (uint32_t)std::lround(lat * 4096.0) * 2654435761u ^ (uint32_t)std::lround(lon * 4096.0) * 2246822519u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return 1.0 + 0.15 * ((h & 0xFFFF) / 32767.5 - 1.0);
}
// The plugin's source must still contain these numbers, or the pictures show something else than the plugin does.
bool tables_match() {
    std::ifstream f(LG_SRC_DIR "/spike/spike_stream.cpp", std::ios::binary);
    if (!f) { std::printf("WARNING: spike_stream.cpp not found, tables not checked\n"); return true; }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string s;
    for (char c : ss.str()) if (!std::isspace((unsigned char)c)) s += c;
    const char* need[] = {
        "kBands[kNumBands]={{0,2500,0},{2500,4000,14},{4000,6500,22},{6500,10000,35},{10000,16000,56},{16000,25000,88},{25000,40000,200},{40000,120000,320},{120000,250000,700},{250000,600000,1500}}",
        "depth==kTreeDepth?0.0f:(float)(size_m/48.0)", "kTreeDepth=8;", "kSplitK=4.0;", "kXpDefaultBright=0.8f;",
        "depth>=kTreeDepth?1.0f:depth==kTreeDepth-1?0.5f:depth==kTreeDepth-2?0.2f:0.0f", "1.0+0.15*((hsh&0xFFFF)/32767.5-1.0)",
        "returnstd::max(kBands[b].cell_m,c.premerge)*g_qspec.hscale;"};
    bool ok = true;
    for (const char* n : need)
        if (s.find(n) == std::string::npos) { std::printf("view_tool no longer matches spike_stream.cpp: %s\n", n); ok = false; }
    return ok;
}
// X-Plane's street lights (lights.txt BILLBOARD_HW lines), as the plugin reads them.
struct XpLight { float rgb[3] = {1, 1, 1}; float cd = 0; };
XpLight g_xpl[lamps::kNumXpLights];
int read_xp_lights(const std::string& root) {
    FILE* f = std::fopen((root + "/Resources/bitmaps/world/lites/lights.txt").c_str(), "rb");
    if (!f) return 0;
    char line[1024];
    int found = 0;
    while (std::fgets(line, sizeof line, f)) {
        char kw[32], name[96];
        float r, g, b, a, cd;
        if (std::sscanf(line, " %31s %95s %f %f %f %f %fcd", kw, name, &r, &g, &b, &a, &cd) != 7 || std::strcmp(kw, "BILLBOARD_HW")) continue;
        const int id = lamps::xp_light_id(name);
        if (!id || g_xpl[id].cd > 0 || cd <= 0) continue;
        const float m = std::max({r, g, b, 1e-3f});
        g_xpl[id] = {{r / m, g / m, b / m}, cd};
        ++found;
    }
    std::fclose(f);
    return found;
}
struct Tile { int la = 0, lo = 0; std::vector<lamps::RoadLamp> l; std::vector<float> g; };
}  // namespace

int main(int argc, char** argv) {
    std::string cache, root = "D:/SteamLibrary/steamapps/common/X-Plane 12", fwy, out, csv;
    bool from_root = false, draw_xp = true, draw_lg = true, all = false;
    double thin = 0, thin_main = 2.2;
    double pose[7] = {}, xp_edge = 21000, lg_from = 0, radius = 0, expo = 0, haze = 100000, power = 0.55, boost = 0.25, bright = 0.8;
    int W = 1920, H = 1080, q = 2;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto val = [&] { return i + 1 < argc ? argv[++i] : (char*)""; };
        if (a == "--cache") cache = val();
        else if (a == "--root") { root = val(); from_root = true; }
        else if (a == "--pose") { std::istringstream s(val()); for (double& p : pose) s >> p; }
        else if (a == "--size") std::sscanf(val(), "%dx%d", &W, &H);
        else if (a == "--out") out = val();
        else if (a == "--q") q = std::atoi(val());
        else if (a == "--boost") boost = std::atof(val());
        else if (a == "--bright") bright = std::atof(val());
        else if (a == "--xp-edge") xp_edge = std::atof(val()) * 1000;
        else if (a == "--fwy") fwy = val();
        else if (a == "--no-xp") draw_xp = false;
        else if (a == "--no-lg") draw_lg = false;
        else if (a == "--lg-from") lg_from = std::atof(val()) * 1000;
        else if (a == "--all") { all = true; thin = 1000; }
        else if (a == "--thin") thin = std::atof(val()) * 1000;
        else if (a == "--thin-main") thin_main = std::atof(val());
        else if (a == "--radius") radius = std::atof(val()) * 1000;
        else if (a == "--expo") expo = std::atof(val());
        else if (a == "--pow") power = std::atof(val());
        else if (a == "--haze") haze = std::atof(val()) * 1000;
        else if (a == "--csv") csv = val();
        else { std::printf("unknown option %s\n", a.c_str()); return 2; }
    }
    if (out.empty() || pose[6] <= 0 || (cache.empty() && !from_root)) { std::printf("usage: see the top of tests/view_tool.cpp\n"); return 2; }
    if (!tables_match()) return 3;
    const double clat = pose[0], clon = pose[1], calt = pose[2];
    const double vis = spike::radii_for(calt, 0).vis, rad = radius > 0 ? std::min(radius, vis) : vis;
    const spike::QualitySpec qs = spike::quality_spec(q);
    if (!read_xp_lights(root)) std::printf("WARNING: lights.txt not read\n");

    // ---- lamps
    std::vector<Tile> tiles;
    if (!from_root) {
        for (auto [la, lo] : spike::tiles_within(clat, clon, rad)) {
            char nm[64];
            std::snprintf(nm, sizeof nm, "/%+03d%+04d.lgc", la, lo);
            Tile t;
            t.la = la; t.lo = lo;
            if (sim::load_lgc(cache + nm, la, lo, t.l, t.g)) tiles.push_back(std::move(t));
        }
    } else {
        auto packs = scen::scenery_pack_order(root);
        scen::Library lib;
        lib.load(packs, root);
        scen::AirportIndex apts;
        std::unordered_map<std::string, bool> seen;
        for (auto& f : scen::apt_dat_files(packs, root)) apts.add_file(f, seen);
        std::vector<std::pair<std::string, std::shared_ptr<scen::NetDef>>> nets_cache;
        lamps::PlaceOptions opt = spike::Settings::default_place();
        lamps::PlaceStats st;
        for (auto [la, lo] : spike::tiles_within(clat, clon, rad)) {
            Tile t;
            t.la = la; t.lo = lo;
            scen::TileReport rep;
            auto nets = scen::gather_tile_networks(la, lo, packs, lib, nets_cache, rep);
            auto built = lamps::built_map(nets);
            for (auto& n : nets) lamps::place_lamps(n, [](double, double) { return true; }, t.l, st, nullptr, opt, &built);
            lamps::TileMasks masks;
            std::string err, base = scen::base_mesh_path(la, lo, packs);
            scen::ElevGrid elev;
            if (!base.empty()) scen::read_dsf_terrain_file(base, la, lo, 128, elev, lamps::kMaskN, lamps::kDeepWaterM, masks.water, err);
            apts.mask(la, lo, lamps::kMaskN, masks.airport);
            masks.no_base_mesh = base.empty();
            lamps::filter_lamps(t.l, 0, la, lo, masks);
            for (auto& l : t.l) t.g.push_back(elev.at(l.lat, l.lon));
            if (!t.l.empty()) tiles.push_back(std::move(t));
        }
    }

    const sim::Frame fr(clat, clon);
    sim::Camera cam;
    cam.z = calt; cam.hdg = pose[3]; cam.pitch = pose[4]; cam.roll = pose[5]; cam.fov = pose[6]; cam.W = W; cam.H = H;
    cam.set();
    std::vector<float> img((size_t)W * H * 3, 0.0f);
    FILE* cf = csv.empty() ? nullptr : std::fopen(csv.c_str(), "wb");
    if (cf) std::fprintf(cf, "src,x_px,y_px,dist_m,cd,n,r,g,b,cell_m,depth\n");
    // Brightness model, measured lamp by lamp on four screenshots (docs/07): X-Plane draws a light of intensity cd at
    // distance d as a small dot whose light goes with (cd/d^2)^0.55, more when zoomed in (0.85 power of the zoom).
    // Haze and terrain take exp(-(d/100 km)^2) of it, a little more of the green and much more of the blue.
    // X-Plane's own road lamps shine down: from the air they reach us at about a third of that, less in a wide view,
    // and fade out over the last kilometres before their edge.
    const double zoom = cam.k / 2016.0, S2 = 2 * 0.52 * 0.52;
    const double K_lg = (expo > 0 ? expo : 0.78) / (3.14159265 * S2) * std::pow(zoom, 0.85), K_xp = 0.45 * std::pow(zoom, 0.9) * K_lg;
    auto haze_t = [&](double d, int k) {
        if (haze <= 0) return 1.0;
        const double q = d / haze;
        return std::exp(-q * q - (k == 1 ? q / 2.7 : k == 2 ? q / 1.05 : 0.0));
    };
    auto xp_fade = [&](double d) { const double t = std::clamp((xp_edge * 1.01 - d) / (xp_edge * 0.12), 0.0, 1.0); return t * t * (3 - 2 * t); };
    size_t n_view[2] = {};
    auto draw = [&](int src, const geo::Vec3& p, double cd, const float* c, int n, float cell, int depth) {
        double sx, sy, d;
        if (!cam.project(p.x, p.y, p.z, sx, sy, d) || sx < 0 || sy < 0 || sx >= W || sy >= H) return;
        ++n_view[src];
        if (cf) std::fprintf(cf, "%d,%.1f,%.1f,%.0f,%.0f,%d,%.2f,%.2f,%.2f,%.0f,%d\n", src, sx, sy, d, cd, n, c[0], c[1], c[2], cell, depth);
        const double A = (src ? K_lg : K_xp * xp_fade(d)) * std::pow(cd / (d * d) / 2.2e-4, power);
        double a[3];
        for (int k = 0; k < 3; ++k) a[k] = A * c[k] * haze_t(d, k);
        for (int y = (int)sy - 2; y <= (int)sy + 2; ++y)
            for (int x = (int)sx - 2; x <= (int)sx + 2; ++x) {
                if (x < 0 || y < 0 || x >= W || y >= H) continue;
                const double gx = x + 0.5 - sx, gy = y + 0.5 - sy, w = std::exp(-(gx * gx + gy * gy) / S2);
                float* o = &img[((size_t)y * W + x) * 3];
                for (int k = 0; k < 3; ++k) o[k] += (float)(a[k] * w);
            }
    };

    // ---- X-Plane's own lamps, single, out to its edge
    if (draw_xp) {
        for (const Tile& t : tiles) {
            if (spike::tile_near_from(clat, clon, t.la, t.lo) > xp_edge) continue;
            for (size_t i = 0; i < t.l.size(); ++i) {
                const auto& l = t.l[i];
                if (l.far_only || !(l.kind <= 2 || l.kind == lamps::kKindLantern)) continue;
                const geo::Vec3 p = fr.at(l.lat, l.lon, t.g[i] + l.head_m);
                if (std::hypot(p.x, p.y, p.z - calt) > xp_edge) continue;
                const int xi = lamps::lamp_xp_light(l.level);
                const bool xk = xi > 0 && xi < lamps::kNumXpLights && g_xpl[xi].cd > 0;
                draw(0, p, xk ? g_xpl[xi].cd : kKindCd[l.kind] * kXpDefaultBright, xk ? g_xpl[xi].rgb : spike::lamp_color(l.color), 1, 0, 0);
            }
        }
        if (FILE* f = fwy.empty() ? nullptr : std::fopen(fwy.c_str(), "rb")) {  // freeway lamps, which the lamp data lacks (docs/06)
            double r[4];
            const float c[3] = {0.645f, 0.774f, 1.0f};
            while (std::fread(r, 8, 4, f) == 4) {
                if (r[3] > 1.5) continue;  // a main road X-Plane has no lamps on
                const geo::Vec3 p = fr.at(r[0], r[1], r[2] + 14);
                if (std::hypot(p.x, p.y, p.z - calt) <= xp_edge) draw(0, p, r[3] > 0.5 ? 18000 : 21000, c, 1, 0, 0);
            }
            std::fclose(f);
        }
    }

    size_t held = 0, by_band[kNumBands] = {}, view_band[kNumBands] = {};
    // ---- preview: thinned real lamps instead of merged squares. A lamp's rank is its place along the road with the
    // bits reversed, so half the share is exactly every second lamp of the fuller one: lights never move between levels.
    if (draw_lg && thin > 0) {
        auto rank = [](uint32_t i) { double v = 0, b = 0.5; for (; i; i >>= 1, b *= 0.5) if (i & 1) v += b; return v; };
        // Shares are chosen per 1/64 degree block in steps of 2^(1/2), as a plugin with blocks would do it.
        auto one = [&](const geo::Vec3& q, double lat, double lon, uint32_t i, int kind, double cd, const float* c) {
            const double d = std::hypot(q.x, q.y, q.z - calt);
            if (d < (all ? 4000.0 : draw_xp ? xp_edge : 0) || d > vis) return;
            const double bla = (std::floor(lat * 64) + 0.5) / 64, blo = (std::floor(lon * 64) + 0.5) / 64;
            const double bd = std::hypot(spike::ground_dist(clat, clon, bla, blo), calt) * band_jitter(bla, blo);
            const double d0 = thin * (kind == scen::LAMP_HIGHWAY ? 5.0 : kind == 1 ? thin_main : 1.0);
            double f = bd <= d0 ? 1.0 : (d0 / bd) * (d0 / bd);
            f = std::pow(2.0, -0.5 * std::ceil(-2.0 * std::log2(f)));
            if (all) f = 1;
            if (rank(i) >= f) return;
            ++held;
            draw(1, q, cd * std::pow(f, -0.6), c, (int)(1 / f), 0, 0);
        };
        for (const Tile& t : tiles)
            for (uint32_t i = 0; i < t.l.size(); ++i) {
                const auto& l = t.l[i];
                const int xi = lamps::lamp_xp_light(l.level);
                const bool xk = xi > 0 && xi < lamps::kNumXpLights && g_xpl[xi].cd > 0 && (l.kind <= 2 || l.kind == lamps::kKindLantern);
                one(fr.at(l.lat, l.lon, t.g[i] + l.head_m), l.lat, l.lon, i, l.kind, xk ? g_xpl[xi].cd : kKindCd[l.kind % lamps::kNumKinds] * bright, xk ? g_xpl[xi].rgb : spike::lamp_color(l.color));
            }
        if (FILE* f = fwy.empty() ? nullptr : std::fopen(fwy.c_str(), "rb")) {
            double r[4];
            const float c[3] = {0.645f, 0.774f, 1.0f};
            for (uint32_t i = 0; std::fread(r, 8, 4, f) == 4; ++i) {
                const float m[3] = {0.93f, 0.74f, 0.55f};  // value 2: a main road without lamps in the road file
                if (r[3] > 1.5) one(fr.at(r[0], r[1], r[2]), r[0], r[1], i, scen::LAMP_PRIMARY, 11000, m);
                else one(fr.at(r[0], r[1], r[2] + 14), r[0], r[1], i, scen::LAMP_HIGHWAY, r[3] > 0.5 ? 18000 : 21000, c);
            }
            std::fclose(f);
        }
    }
    // ---- LumenGrid's pieces
    if (draw_lg && thin <= 0)
        for (const Tile& t : tiles) {
            const double kx = 111320.0 * std::cos((t.la + 0.5) * geo::kDeg);
            const double tn = std::hypot(spike::tile_near_from(clat, clon, t.la, t.lo), calt);
            const int max_d = tn < 80000.0 ? kTreeDepth : 4;
            struct Node { int d, ix, iy; std::vector<uint32_t> idx; };
            std::vector<Node> stack;
            stack.push_back({0, 0, 0, {}});
            for (uint32_t i = 0; i < t.l.size(); ++i) stack[0].idx.push_back(i);
            while (!stack.empty()) {
                Node nd = std::move(stack.back());
                stack.pop_back();
                if (nd.idx.empty()) continue;
                double sla = 0, slo = 0, sh = 0;
                for (uint32_t i : nd.idx) { sla += t.l[i].lat; slo += t.l[i].lon; sh += t.g[i] + t.l[i].head_m; }
                const double n = (double)nd.idx.size(), la = sla / n, lo = slo / n, hh = sh / n;
                const double deg = 1.0 / (1 << nd.d), s = t.la + nd.iy * deg, w = t.lo + nd.ix * deg;
                double r = 0;
                for (double a : {s, s + deg}) for (double b : {w, w + deg}) r = std::max(r, spike::ground_dist(la, lo, a, b));
                const geo::Vec3 pc = fr.at(la, lo, hh);
                const double near_m = std::max(0.0, std::hypot(pc.x, pc.y, pc.z - calt) - r), size = std::max(deg * 110574.0, deg * kx);
                if (near_m > vis) continue;
                if (nd.d < max_d && near_m < 4.0 * size) {
                    Node ch[4];
                    for (int k = 0; k < 4; ++k) ch[k] = {nd.d + 1, nd.ix * 2 + (k & 1), nd.iy * 2 + (k >> 1), {}};
                    const int N = 1 << (nd.d + 1);
                    for (uint32_t i : nd.idx) {
                        const int ix = std::clamp((int)((t.l[i].lon - t.lo) * N), nd.ix * 2, nd.ix * 2 + 1), iy = std::clamp((int)((t.l[i].lat - t.la) * N), nd.iy * 2, nd.iy * 2 + 1);
                        ch[(iy - nd.iy * 2) * 2 + ix - nd.ix * 2].idx.push_back(i);
                    }
                    for (auto& c : ch) stack.push_back(std::move(c));
                    continue;
                }
                int b = 0;
                const double jit = band_jitter(la, lo);
                while (b < kNumBands - 1 && near_m >= kBands[b].far_m * jit) ++b;
                // Bands 0-1 only show past ATTR_LOD 750 m + radius, which X-Plane stretches like its own lamps'.
                if (b <= 1 && std::hypot(pc.x, pc.y, pc.z - calt) < (750.0 + r) * xp_edge / 750.0) continue;
                if (near_m < lg_from) continue;
                geo::Vec3 e, no, u;
                geo::enu_axes(la, lo, e, no, u);
                const geo::Vec3 O = geo::to_ecef(la, lo, hh);
                const float xw = xp_weight(nd.d), pre = premerge_for(nd.d, size);
                std::vector<spike::SrcLamp> src;
                src.reserve(nd.idx.size());
                for (uint32_t i : nd.idx) {
                    const auto& l = t.l[i];
                    const geo::Vec3 d = geo::to_ecef(l.lat, l.lon, t.g[i] + l.head_m) - O;
                    src.push_back({(float)d.dot(e), (float)d.dot(u), (float)-d.dot(no), l.color, l.level, kKindCd[l.kind % lamps::kNumKinds] * spike::kLevel[l.level & 3], l.far_only,
                                   (uint8_t)(l.kind == lamps::kKindHeadlights || l.kind == lamps::kKindTaillights ? spike::kClsTraffic
                                             : l.kind == lamps::kKindHouse ? spike::kClsHouse : l.kind == scen::LAMP_HIGHWAY ? spike::kClsMotorway : spike::kClsStreet)});
                    const int xi = lamps::lamp_xp_light(l.level);
                    if (xw > 0 && xi > 0 && xi < lamps::kNumXpLights && g_xpl[xi].cd > 0 && (l.kind <= 2 || l.kind == lamps::kKindLantern)) {
                        auto& sl = src.back();
                        const float* own = spike::lamp_color(l.color);
                        for (int k = 0; k < 3; ++k) sl.rgb[k] = own[k] + (g_xpl[xi].rgb[k] - own[k]) * xw;
                        const float m = std::max({sl.rgb[0], sl.rgb[1], sl.rgb[2]});
                        for (float& c : sl.rgb) c /= m;
                        sl.cd += (g_xpl[xi].cd / kXpDefaultBright - sl.cd) * xw;
                    }
                }
                std::vector<spike::LodLight> li = spike::build_lod_levels(src, {{0, 0, pre}})[0].lights;
                const float cell = b == 0 ? 0.0f : std::max(kBands[b].cell_m, pre) * qs.hscale;
                if (cell > pre * 1.001f) li = spike::merge_lights(li, cell);
                else if (b == 0) li.erase(std::remove_if(li.begin(), li.end(), [](const spike::LodLight& x) { return x.far_only != 0; }), li.end());
                held += li.size();
                by_band[b] += li.size();
                const size_t v0 = n_view[1];
                for (const auto& l : li) {
                    const geo::Vec3 q0{O.x + e.x * l.x + u.x * l.y - no.x * l.z, O.y + e.y * l.x + u.y * l.y - no.y * l.z, O.z + e.z * l.x + u.z * l.y - no.z * l.z};
                    const geo::Vec3 d = q0 - fr.o;
                    const float c[3] = {l.r, l.g, l.b};
                    draw(1, {d.dot(fr.e), d.dot(fr.n), d.dot(fr.u)}, spike::merged_cd(l, (float)boost, std::max(cell, pre)) * bright, c, l.n, std::max(cell, pre), nd.d);
                }
                view_band[b] += n_view[1] - v0;
            }
        }
    if (cf) std::fclose(cf);
    std::printf("X-Plane lamps in view %zu, LumenGrid held %zu, in view %zu; in view per band:", n_view[0], held, n_view[1]);
    for (size_t v : view_band) std::printf(" %zu", v);
    std::printf("\n");

    // ---- picture: night background plus lights, filmic-ish curve, display gamma
    // Background: black ground near the aircraft, air glowing in the city's light further out, a sky that gets dark
    // above the horizon (levels between screenshots E and F, whose exposure differs).
    const float air[3] = {0.0060f, 0.0036f, 0.0013f}, base[3] = {0.0006f, 0.0005f, 0.0004f};
    auto background = [&](double x, double y, float bg[3]) {
        double gx, gy, d;
        double a = 1;
        if (cam.ground(x + 0.5, y + 0.5, 0, gx, gy, d)) a = 1.0 - std::exp(-std::pow(d / 32000.0, 1.5));
        else {
            const double rx = (x + 0.5 - 0.5 * W) / cam.k, ry = (0.5 * H - y - 0.5) / cam.k;
            const double up = (cam.f.z + rx * cam.r.z + ry * cam.u.z) / std::sqrt(1 + rx * rx + ry * ry);
            const double dip = std::sqrt(2.0 * std::max(1.0, calt) / 6371000.0);
            a = std::exp(-std::max(0.0, up + dip) / 0.10);
        }
        for (int c = 0; c < 3; ++c) bg[c] = base[c] + air[c] * (float)(haze > 0 ? a : 0);
    };
    std::vector<uint8_t> png((size_t)W * H * 4);
    for (size_t i = 0; i < (size_t)W * H; ++i) {
        float bg[3];
        background((double)(i % W), (double)(i / W), bg);
        for (int c = 0; c < 3; ++c) {
            const float v = bg[c] + img[i * 3 + c], t = v < 0.5f ? v : 1.0f - 0.5f * std::exp(-(v - 0.5f) / 0.5f);
            png[i * 4 + c] = (uint8_t)std::lround(255.0f * std::pow(std::min(1.0f, t), 1.0f / 2.2f));
        }
        png[i * 4 + 3] = 255;
    }
    write_png_rgba(out + ".png", W, H, png.data());
    if (FILE* f = std::fopen((out + ".bmp").c_str(), "wb")) {
        const uint32_t rs = ((uint32_t)W * 3 + 3) & ~3u, sz = rs * H;
        uint8_t h[54] = {'B', 'M'};
        auto p32 = [&](int o, uint32_t v) { for (int k = 0; k < 4; ++k) h[o + k] = (uint8_t)(v >> (8 * k)); };
        p32(2, 54 + sz); p32(10, 54); p32(14, 40); p32(18, (uint32_t)W); p32(22, (uint32_t)H); h[26] = 1; h[28] = 24; p32(34, sz);
        std::fwrite(h, 1, 54, f);
        std::vector<uint8_t> row(rs, 0);
        for (int y = H - 1; y >= 0; --y) {
            for (int x = 0; x < W; ++x) for (int c = 0; c < 3; ++c) row[x * 3 + c] = png[((size_t)y * W + x) * 4 + 2 - c];
            std::fwrite(row.data(), 1, rs, f);
        }
        std::fclose(f);
    }
    return 0;
}
