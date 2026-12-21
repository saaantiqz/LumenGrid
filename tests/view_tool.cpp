// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Host tool: places the lamps around a camera from the installed scenery, picks pieces and bands like the
// plugin (split while nearer than 4x the piece size, band from the nearest point), merges them square (1.1.1,
// "Ultra") and along the view (quality High / Medium / Low), and counts the lights held and in view. Renders a
// crude additive view of each to PNG for a side-by-side look. Read-only on the X-Plane folder.
//   view_tool <xplane_root> <lat> <lon> <alt_m> <heading> <pitch> <radius_km> <out_prefix> [fov_deg] [width] [height]
#include "common/png_write.h"
#include "lamps/placer.h"
#include "scenery/airports.h"
#include "scenery/scenery.h"
#include "spike/lamp_obj.h"
#include "spike/stream_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

using namespace lg;

namespace {
constexpr double kDeg = 3.14159265358979323846 / 180.0, kR = 6371000.0;
constexpr float kKindCd[lamps::kNumKinds] = {7500.0f, 19500.0f, 28300.0f, 4500.0f, 1800.0f, 14000.0f, 3500.0f, 26000.0f, 4500.0f, 3400.0f};
struct Band { double near_m, far_m, cell_m; };
const Band kBands[10] = {{0, 2500, 0},         {2500, 4000, 20},       {4000, 6500, 32},      {6500, 10000, 50},  {10000, 16000, 80},
                         {16000, 25000, 125},  {25000, 40000, 200},    {40000, 120000, 320},  {120000, 250000, 700}, {250000, 600000, 1500}};
int band_for(double d) {
    for (int b = 0; b < 9; ++b)
        if (d < kBands[b].far_m) return b;
    return 9;
}
struct L { double e, n, u; float r, g, b, cd; uint8_t far_only, cls; };  // camera-centred metres (u: up, curvature applied)
}  // namespace

int main(int argc, char** argv) {
    if (argc < 9) {
        std::printf("usage: view_tool <xplane_root> <lat> <lon> <alt_m> <heading> <pitch> <radius_km> <out_prefix> [fov] [W] [H]\n");
        return 2;
    }
    const std::string root = argv[1];
    const double clat = std::atof(argv[2]), clon = std::atof(argv[3]), alt = std::atof(argv[4]), hdg = std::atof(argv[5]) * kDeg,
                 pit = std::atof(argv[6]) * kDeg, rad_m = std::atof(argv[7]) * 1000.0;
    const std::string out = argv[8];
    const double fov = argc > 9 ? std::atof(argv[9]) : 60.0;
    const int W = argc > 10 ? std::atoi(argv[10]) : 1920, H = argc > 11 ? std::atoi(argv[11]) : 1080;
    const double vis = spike::radii_for(alt, 0).vis;

    auto packs = scen::scenery_pack_order(root);
    scen::Library lib;
    lib.load(packs, root);
    scen::AirportIndex apts;
    std::unordered_map<std::string, bool> seen;
    for (auto& f : scen::apt_dat_files(packs, root)) apts.add_file(f, seen);
    const double kx0 = 111320.0 * std::cos(clat * kDeg), ky = 110574.0;
    auto keep = [&](double la, double lo) {
        const double dx = (lo - clon) * kx0, dy = (la - clat) * ky;
        return dx * dx + dy * dy <= rad_m * rad_m;
    };
    std::vector<lamps::RoadLamp> all;
    std::vector<float> ground;
    lamps::PlaceStats st;
    lamps::PlaceOptions opt;
    opt.traffic = 0.7f;
    opt.houses = 0.7f;
    std::vector<std::pair<std::string, std::shared_ptr<scen::NetDef>>> cache;
    const double dlat = rad_m / ky, dlon = rad_m / kx0;
    for (int la = (int)std::floor(clat - dlat); la <= (int)std::floor(clat + dlat); ++la)
        for (int lo = (int)std::floor(clon - dlon); lo <= (int)std::floor(clon + dlon); ++lo) {
            scen::TileReport rep;
            auto nets = scen::gather_tile_networks(la, lo, packs, lib, cache, rep);
            const size_t before = all.size();
            auto built = lamps::built_map(nets);
            for (auto& n : nets) lamps::place_lamps(n, keep, all, st, nullptr, opt, &built);
            lamps::TileMasks masks;
            std::string err, base = scen::base_mesh_path(la, lo, packs);
            scen::ElevGrid elev;
            if (!base.empty()) scen::read_dsf_terrain_file(base, la, lo, 128, elev, lamps::kMaskN, lamps::kDeepWaterM, masks.water, err);
            apts.mask(la, lo, lamps::kMaskN, masks.airport);
            masks.no_base_mesh = base.empty();
            lamps::filter_lamps(all, before, la, lo, masks);
            for (size_t i = ground.size(); i < all.size(); ++i) ground.push_back(elev.at(all[i].lat, all[i].lon));
            std::printf("tile %+03d%+04d: %zu lamps so far\n", la, lo, all.size());
        }

    // Pieces: per lamp, the quadtree node the plugin would show it in (1/2^d degree, split while nearer than 4x size).
    struct Piece { double sla = 0, slo = 0, sh = 0; std::vector<uint32_t> idx; int band = 0; double near = 0, size = 0, d = 0; };
    std::map<uint64_t, Piece> pieces;
    for (uint32_t i = 0; i < all.size(); ++i) {
        const auto& lp = all[i];
        const int tla = (int)std::floor(lp.lat), tlo = (int)std::floor(lp.lon);
        const double kx = 111320.0 * std::cos((tla + 0.5) * kDeg);
        const double tile_near = spike::tile_near_from(clat, clon, tla, tlo);
        const int max_d = std::hypot(tile_near, alt) < 80000.0 ? 8 : 4;
        int d = 0;
        double near = 0, size = 0;
        for (;; ++d) {
            const double deg = 1.0 / (1 << d);
            const double s = tla + std::floor((lp.lat - tla) / deg) * deg, w = tlo + std::floor((lp.lon - tlo) / deg) * deg;
            const double nla = std::clamp(clat, s, s + deg), nlo = std::clamp(clon, w, w + deg);
            near = std::hypot(spike::ground_dist(clat, clon, nla, nlo), alt - ground[i]);
            size = std::max(deg * 110574.0, deg * kx);
            if (d >= max_d || near >= 4.0 * size) break;
        }
        const double deg = 1.0 / (1 << d);
        const uint64_t key = ((uint64_t)(uint32_t)(tla + 100) << 48) ^ ((uint64_t)(uint32_t)(tlo + 200) << 36) ^ ((uint64_t)d << 32) ^
                             ((uint64_t)(uint32_t)std::floor((lp.lat - tla) / deg) << 16) ^ (uint64_t)(uint32_t)std::floor((lp.lon - tlo) / deg);
        Piece& p = pieces[key];
        p.sla += lp.lat; p.slo += lp.lon; p.sh += ground[i] + lp.head_m;
        p.idx.push_back(i);
        p.near = near; p.size = size; p.d = d;
    }

    // Camera frame.
    auto to_cam = [&](double la, double lo, double h, double& e, double& n, double& u) {
        e = (lo - clon) * 111320.0 * std::cos(0.5 * (la + clat) * kDeg);
        n = (la - clat) * ky;
        u = h - alt - (e * e + n * n) / (2 * kR);
    };
    const double fe = std::sin(hdg) * std::cos(pit), fn = std::cos(hdg) * std::cos(pit), fu = std::sin(pit);  // forward
    const double re = std::cos(hdg), rn = -std::sin(hdg);                                                      // right
    const double ue = -std::sin(hdg) * std::sin(pit), un = -std::cos(hdg) * std::sin(pit), uu = std::cos(pit); // up
    const double th = std::tan(fov * kDeg / 2), tv = th * H / W, px = fov * kDeg / W;

    struct Var { const char* name; float qpx, hs; int kmax; };
    const Var vars[] = {{"ultra_square", 0, 1, 1}, {"p06k4", 0.6f, 1.0f, 4}, {"p1k8", 1.0f, 1.0f, 8}, {"medium", 2.5f, 1.25f, 8}, {"low", 4.0f, 1.6f, 16}};
    for (const Var& v : vars) {
        size_t held = 0, view = 0, by_band_view[10] = {}, by_band_held[10] = {};
        std::vector<float> img((size_t)W * H * 3, 0.0f);
        for (auto& [key, p] : pieces) {
            const size_t n = p.idx.size();
            const double la = p.sla / n, lo = p.slo / n, hh = p.sh / n;
            if (p.near > vis) continue;
            const int b = band_for(p.near);
            // Lights in the piece's frame (x east, z south).
            const double kx = 111320.0 * std::cos(la * kDeg);
            std::vector<spike::LodLight> src;
            for (uint32_t i : p.idx) {
                const auto& lp = all[i];
                if (b == 0 && lp.far_only) continue;
                const float* c = spike::lamp_color(lp.color);
                src.push_back({(float)((lp.lon - lo) * kx), (float)(ground[i] + lp.head_m - hh), (float)(-(lp.lat - la) * ky), c[0], c[1], c[2],
                               kKindCd[lp.kind % lamps::kNumKinds] * spike::kLevel[lp.level & 3], lp.far_only,
                               (uint8_t)(lp.kind == lamps::kKindHeadlights || lp.kind == lamps::kKindTaillights ? 1 : lp.kind == lamps::kKindHouse ? 2 : 0)});
            }
            const float pre = p.d >= 8 ? 0.0f : (float)(p.size / 40.0);
            if (pre > 0) src = spike::merge_lights(src, pre);  // pieces keep lights pre-merged at 1/40 of their size
            const float cell = b == 0 ? 0.0f : (float)(std::max<double>(kBands[b].cell_m, pre) * v.hs);
            std::vector<spike::LodLight> m;
            if (cell > 0) {
                int k = 1;
                double ang = 0;
                if (v.qpx > 0) {
                    const double rho = p.near + 0.5 * p.size * 0.7;
                    k = spike::radial_k(spike::radial_ratio(v.qpx * px, rho, alt - hh, cell), 1, v.kmax);
                    double e, nn, u;
                    to_cam(la, lo, hh, e, nn, u);
                    const double brg = std::atan2(-e, -nn);  // piece -> camera
                    ang = spike::sector_angle(spike::radial_sector(std::atan2(-std::cos(brg), std::sin(brg)), -1));
                }
                m = (k > 1 || cell > pre * 1.001f) ? spike::merge_lights_aniso(src, cell, k, (float)ang) : src;
            } else m = src;
            held += m.size();
            by_band_held[b] += m.size();
            for (const auto& l : m) {
                double e, nn, u;
                to_cam(la - l.z / ky, lo + l.x / kx, hh + l.y, e, nn, u);
                const double zc = e * fe + nn * fn + u * fu;
                if (zc <= 1) continue;
                const double xc = e * re + nn * rn, yc = e * ue + nn * un + u * uu;
                const double sx = (xc / zc / th * 0.5 + 0.5) * W, sy = (0.5 - yc / zc / tv * 0.5) * H;
                if (sx < 0 || sy < 0 || sx >= W || sy >= H) continue;
                ++view;
                ++by_band_view[b];
                const double dist2 = e * e + nn * nn + u * u;
                const float I = (float)(l.cd / dist2 * 4000.0);
                const int ix = (int)sx, iy = (int)sy;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int x = ix + dx, y = iy + dy;
                        if (x < 0 || y < 0 || x >= W || y >= H) continue;
                        const double gx = x + 0.5 - sx, gy = y + 0.5 - sy, wgt = std::exp(-(gx * gx + gy * gy) / (2 * 0.6 * 0.6));
                        float* pp = &img[((size_t)y * W + x) * 3];
                        pp[0] += (float)(I * wgt * l.r); pp[1] += (float)(I * wgt * l.g); pp[2] += (float)(I * wgt * l.b);
                    }
            }
        }
        std::printf("%-13s held %8zu  in view %8zu  | in view per band:", v.name, held, view);
        for (int b = 0; b < 10; ++b) std::printf(" %zu", by_band_view[b]);
        std::printf("\n");
        std::vector<uint8_t> png((size_t)W * H * 4);
        for (size_t i = 0; i < (size_t)W * H; ++i) {
            for (int c = 0; c < 3; ++c) png[i * 4 + c] = (uint8_t)(255.0f * (1.0f - std::exp(-img[i * 3 + c])));
            png[i * 4 + 3] = 255;
        }
        write_png_rgba(out + "_" + v.name + ".png", W, H, png.data());
        // Zoomed strip just below the horizon (the far field), 3x, for comparing variants pixel by pixel.
        {
            const int hy = (int)((0.5 - std::tan(-pit) / tv * 0.5) * H);
            const int x0 = W * 2 / 5, zw = W / 5, y0 = std::clamp(hy - 10, 0, H - 1), zh = std::min(90, H - y0), Z = 3;
            std::vector<uint8_t> z((size_t)zw * Z * zh * Z * 4);
            for (int y = 0; y < zh * Z; ++y)
                for (int x = 0; x < zw * Z; ++x)
                    std::memcpy(&z[((size_t)y * zw * Z + x) * 4], &png[((size_t)(y0 + y / Z) * W + x0 + x / Z) * 4], 4);
            write_png_rgba(out + "_" + v.name + "_zoom.png", zw * Z, zh * Z, z.data());
        }
    }
    return 0;
}
