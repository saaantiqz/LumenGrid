// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Host tool: reads the road networks X-Plane draws around a point, places lamps, prints statistics
// and renders a top-down PNG of the result. Read-only on the X-Plane folder.
//   roads_tool <xplane_root> <lat> <lon> <radius_km> <out.png>
#include "common/png_write.h"
#include "lamps/placer.h"
#include "scenery/airports.h"
#include "scenery/scenery.h"

#include <chrono>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace lg;

static double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main(int argc, char** argv) {
    if (argc < 6) { std::printf("usage: roads_tool <xplane_root> <lat> <lon> <radius_km> <out.png>\n"); return 2; }
    std::string root = argv[1];
    double clat = std::atof(argv[2]), clon = std::atof(argv[3]), rad_km = std::atof(argv[4]);
    double t0 = now_ms();
    auto packs = scen::scenery_pack_order(root);
    scen::Library lib;
    lib.load(packs, root);
    std::printf("%zu scenery packs, %zu library entries (%.0f ms)\n", packs.size(), lib.size(), now_ms() - t0);

    const double kx = 111320.0 * std::cos(clat * 3.14159265358979 / 180.0), ky = 110574.0, r_m = rad_km * 1000.0;
    auto keep = [&](double la, double lo) {
        double dx = (lo - clon) * kx, dy = (la - clat) * ky;
        return dx * dx + dy * dy <= r_m * r_m;
    };
    lamps::PlaceOptions opt;  // optional 6th argument "lit": light roads between towns everywhere (1.1.0 behaviour)
    if (argc > 6 && std::string(argv[6]) == "lit") opt.motorway = opt.country = 1;
    std::vector<lamps::RoadLamp> all;
    lamps::PlaceStats st;
    std::vector<std::pair<std::string, std::shared_ptr<scen::NetDef>>> cache;
    double ta = now_ms();
    scen::AirportIndex apts;
    std::unordered_map<std::string, bool> seen;
    auto apt_files = scen::apt_dat_files(packs, argv[1]);
    for (auto& f : apt_files) apts.add_file(f, seen);
    std::printf("airports: %zu files, %zu airports, %zu runways, %zu boundaries, %zu areas (%.0f ms)\n", apt_files.size(), apts.airports, apts.runways,
                apts.boundaries, apts.polys.size(), now_ms() - ta);
    double dlat = r_m / ky, dlon = r_m / kx;
    for (int la = (int)std::floor(clat - dlat); la <= (int)std::floor(clat + dlat); ++la)
        for (int lo = (int)std::floor(clon - dlon); lo <= (int)std::floor(clon + dlon); ++lo) {
            double t1 = now_ms();
            scen::TileReport rep;
            auto nets = scen::gather_tile_networks(la, lo, packs, lib, cache, rep);
            double t2 = now_ms();
            size_t before = all.size();
            auto built = lamps::built_map(nets);
            for (auto& n : nets) lamps::place_lamps(n, keep, all, st, nullptr, opt, &built);
            lamps::TileMasks masks;
            std::string err, base = scen::base_mesh_path(la, lo, packs);
            scen::ElevGrid elev;
            if (!base.empty()) scen::read_dsf_terrain_file(base, la, lo, 64, elev, lamps::kMaskN, lamps::kDeepWaterM, masks.water, err);
            apts.mask(la, lo, lamps::kMaskN, masks.airport);
            masks.no_base_mesh = base.empty();
            auto fs = lamps::filter_lamps(all, before, la, lo, masks);
            std::printf("tile %+03d%+04d: removed %zu on water, %zu on airports%s\n", la, lo, fs.water, fs.airport, masks.no_base_mesh ? " (no base mesh: ocean)" : "");
            std::printf("tile %+03d%+04d: read %.0f ms, place %.0f ms\n", la, lo, t2 - t1, now_ms() - t2);
            for (auto& l : rep.lines) std::printf("   %s\n", l.c_str());
        }
    size_t kinds[3] = {}, colors[3] = {}, extra[lamps::kNumKinds] = {}, col8[8] = {}, xp = 0;
    for (auto& l : all) {
        ++extra[l.kind % lamps::kNumKinds];
        ++col8[l.color % 8];
        if (lamps::lamp_xp_light(l.level)) ++xp;
        if (l.kind < 3) { ++kinds[l.kind]; ++colors[l.color % 3]; }
    }
    std::printf("lanterns %zu, security lights %zu, with an X-Plane light %zu | all colours: HPS %zu, 3000K %zu, 4000K %zu, cool %zu, 2700K %zu\n", extra[8],
                extra[9], xp, col8[0], col8[1], col8[2], col8[3], col8[7]);
    std::printf("extra: headlights %zu, taillights %zu, lots %zu, houses %zu, masts %zu, all lights %zu\n", extra[3], extra[4], extra[5], extra[6], extra[7], all.size());
    std::printf("chains %zu (with lamp rules %zu), road %.0f km, candidates %zu, lamps %zu (%.1f per road km)\n", st.chains, st.chains_with_rules,
                st.road_km, st.candidates, all.size(), st.road_km > 0 ? all.size() / st.road_km : 0.0);
    std::printf("kinds: residential %zu, primary %zu, highway %zu | colours: HPS %zu, 3000K %zu, 4000K %zu | total %.0f ms\n", kinds[0], kinds[1],
                kinds[2], colors[0], colors[1], colors[2], now_ms() - t0);

    // Top-down render: north up, additive.
    const int W = 2048;
    std::vector<float> acc(size_t(W) * W * 3, 0.0f);
    static const float col[3][3] = {{1.0f, 0.46f, 0.18f}, {1.0f, 0.70f, 0.42f}, {1.0f, 0.82f, 0.64f}};
    for (auto& l : all) {
        double dx = (l.lon - clon) * kx, dy = (l.lat - clat) * ky;
        int px = (int)((dx / r_m * 0.5 + 0.5) * W), py = (int)((0.5 - dy / r_m * 0.5) * W);
        if (px < 0 || py < 0 || px >= W || py >= W) continue;
        float w = l.kind == scen::LAMP_HIGHWAY ? 0.5f : 0.25f;
        for (int c = 0; c < 3; ++c) acc[(size_t(py) * W + px) * 3 + c] += col[l.color % 3][c] * w;
    }
    std::vector<uint8_t> img(size_t(W) * W * 4);
    for (size_t i = 0; i < size_t(W) * W; ++i) {
        for (int c = 0; c < 3; ++c) img[i * 4 + c] = (uint8_t)std::min(255.0f, 255.0f * std::sqrt(std::min(1.0f, acc[i * 3 + c])));
        img[i * 4 + 3] = 255;
    }
    bool ok = write_png_rgba(argv[5], W, W, img.data());
    std::printf("wrote %s: %s\n", argv[5], ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
