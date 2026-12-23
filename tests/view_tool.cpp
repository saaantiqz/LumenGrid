// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Host tool: draws what a camera sees at night, the way the plugin and the simulator put it together, so a change
// to the far lights can be judged without X-Plane. Which lamps are drawn, their colours and intensities come from the
// plugin's own code (spike/far_look.h). X-Plane's own lamps (which end at --xp-edge) are drawn from the same lamps.
// The brightness model is measured on screenshots with LumenGrid on and off (docs/07). Read-only on the X-Plane folder.
//   view_tool --cache DIR | --root XPLANE   lamps from lamp cache files, or placed from the installed scenery
//             --pose "lat lon alt hdg pitch roll fov" [--size 1920x1080] --out PREFIX
//             [--q 0..3] [--boost A] [--bright B] [--xp-edge KM] [--no-xp] [--no-lg]
//             [--radius KM] [--expo K] [--haze KM] [--csv FILE]
//             [--no-ground] without the light X-Plane's lamps throw on the ground; [--wires FILE] power lines in front of the
//             lights, one per line: any word, then lat lon lat lon...
//             [--ground KM] where half of X-Plane's ground light is gone (else from the field of view); [--no-glow] nothing for it past there
//             [--all] every lamp, whatever the distance; [--alpha MRAD] [--rows N] [--unhaze S] to try other settings
#include "common/png_write.h"
#include "look_sim.h"
#include "scenery/airports.h"
#include "scenery/scenery.h"
#include "spike/far_look.h"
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
// X-Plane's street lights (lights.txt BILLBOARD_HW lines), as the plugin reads them.
spike::XpLight g_xpl[lamps::kNumXpLights];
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
    std::string cache, root = "D:/SteamLibrary/steamapps/common/X-Plane 12", out, csv;
    bool from_root = false, draw_xp = true, draw_lg = true, ground_light = true;
    double ground_mid = 0;
    uint8_t states = spike::kGlowNear | spike::kGlowFar;
    std::string wires;
    double alpha = -1, rows = -1, unhaze = 0.6;
    double craft_at[4] = {}, pose[7] = {}, xp_edge = 21000, radius = 0, round_m = 0, expo = 0, haze = 100000, power = 0.55, boost = 0.25, bright = 0.8;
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
        else if (a == "--no-xp") draw_xp = false;
        else if (a == "--no-lg") draw_lg = false;
        else if (a == "--no-ground") ground_light = false;
        else if (a == "--no-glow") states = spike::kGlowNear;
        else if (a == "--ground") ground_mid = std::atof(val()) * 1000;
        else if (a == "--wires") wires = val();
        else if (a == "--all") alpha = 0;
        else if (a == "--alpha") alpha = std::atof(val()) / 1000;
        else if (a == "--rows") rows = std::atof(val());
        else if (a == "--unhaze") unhaze = std::atof(val());
        else if (a == "--round") round_m = std::atof(val()) * 1000;  // an outside view this far from the aircraft (spike_stream.cpp, tick_been)
        else if (a == "--craft") std::sscanf(val(), "%lf,%lf,%lf,%lf", &craft_at[0], &craft_at[1], &craft_at[2], &craft_at[3]);
        else if (a == "--radius") radius = std::atof(val()) * 1000;
        else if (a == "--expo") expo = std::atof(val());
        else if (a == "--pow") power = std::atof(val());
        else if (a == "--haze") haze = std::atof(val()) * 1000;
        else if (a == "--csv") csv = val();
        else { std::printf("unknown option %s\n", a.c_str()); return 2; }
    }
    if (out.empty() || pose[6] <= 0 || (cache.empty() && !from_root)) { std::printf("usage: see the top of tests/view_tool.cpp\n"); return 2; }
    const double clat = pose[0], clon = pose[1], calt = pose[2];
    if (ground_mid <= 0) ground_mid = spike::ground_light_mid(pose[6]);
    const double vis = spike::radii_for(calt, 0).vis, rad = radius > 0 ? std::min(radius, vis) : vis;
    if (alpha < 0) alpha = spike::quality_spec(q).alpha;
    if (rows < 0) rows = spike::quality_spec(q).rows;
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
    if (cf) std::fprintf(cf, "src,x_px,y_px,dist_m,cd,road,r,g,b\n");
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
    // Power lines: X-Plane draws each wire at least a pixel thick; what is behind it is covered (0: nothing there).
    std::vector<float> wire((size_t)W * H, 0.0f);
    if (!wires.empty()) {
        std::ifstream f(wires);
        std::string line, word;
        while (std::getline(f, line)) {
            std::istringstream is(line);
            is >> word;
            std::vector<std::pair<double, double>> pts;
            for (double la, lo; is >> la >> lo;) pts.push_back({la, lo});
            for (size_t i = 1; i < pts.size(); ++i)
                for (double h : {25.8, 30.3, 35.6}) {
                    double ax, ay, ad, bx, by, bd;
                    const double gnd = 30.0;  // about right for Los Angeles
                    const geo::Vec3 a = fr.at(pts[i - 1].first, pts[i - 1].second, gnd + h), b = fr.at(pts[i].first, pts[i].second, gnd + h);
                    if (!cam.project(a.x, a.y, a.z, ax, ay, ad) || !cam.project(b.x, b.y, b.z, bx, by, bd) || std::min(ad, bd) > 20000) continue;
                    const double len = std::hypot(bx - ax, by - ay);
                    if (len > 4000) continue;
                    for (int k = 0, n = (int)len + 1; k <= n; ++k) {
                        const double t = (double)k / n;
                        const int x = (int)(ax + (bx - ax) * t), y = (int)(ay + (by - ay) * t);
                        if (x < 0 || y < 0 || x >= W || y >= H) continue;
                        float& w = wire[(size_t)y * W + x];
                        const float d = (float)(ad * bd / (bd + (ad - bd) * t));
                        w = w > 0 ? std::min(w, d) : d;
                    }
                }
        }
    }
    auto draw = [&](int src, const geo::Vec3& p, double cd, const float* c, int road) {
        double sx, sy, d;
        if (!cam.project(p.x, p.y, p.z, sx, sy, d) || sx < 0 || sy < 0 || sx >= W || sy >= H) return;
        ++n_view[src];
        if (cf) std::fprintf(cf, "%d,%.1f,%.1f,%.0f,%.0f,%d,%.2f,%.2f,%.2f\n", src, sx, sy, d, cd, road, c[0], c[1], c[2]);
        double A = (src ? K_lg : K_xp * xp_fade(d)) * std::pow(cd / (d * d) / 2.2e-4, power);
        if (cd > 11000) A *= std::pow(cd / 11000, 0.14);  // strong lamps come out brighter than that (docs/07 section 9)
        if (!src && ground_light) {  // on the ground under a lamp: measured on two pictures (docs/07 section 9)
            A += K_lg * std::pow(0.8 * cd / (d * d) / 2.2e-4, power) * 2.5 * std::max(0.0, cam.z - p.z) / d * (1 - spike::glow_share(d, ground_mid)) * (road <= 1 ? 1.0 : 0.25);
        }
        double a[3];
        for (int k = 0; k < 3; ++k) a[k] = A * c[k] * haze_t(d, k);
        for (int y = (int)sy - 2; y <= (int)sy + 2; ++y)
            for (int x = (int)sx - 2; x <= (int)sx + 2; ++x) {
                if (x < 0 || y < 0 || x >= W || y >= H) continue;
                if (const float wd = wire[(size_t)y * W + x]; wd > 0 && wd < d) continue;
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
                if (xi > 0 && xi < lamps::kNumXpLights && g_xpl[xi].cd > 0) draw(0, p, g_xpl[xi].cd, g_xpl[xi].rgb, l.road);  // the others are ours alone
            }
        }
    }

    size_t held = 0, by_dist[5] = {}, both = 0, both_view = 0;
    // ---- LumenGrid: the plugin's own rule for which lamps are drawn (spike::far_lights), on the lamps themselves
    if (draw_lg) {
        spike::FarView fv;
        fv.alpha = (float)alpha; fv.rows = (float)rows; fv.power = 0.25f + (float)boost; fv.unhaze = (float)unhaze;
        constexpr int N = 8;  // 1/8 degree blocks, each in its own flat frame, as the plugin's pieces are
        std::vector<spike::LodLight> in, res;
        for (const Tile& t : tiles) {
            std::vector<std::vector<uint32_t>> idx(N * N);
            for (uint32_t i = 0; i < t.l.size(); ++i)
                idx[std::clamp((int)((t.l[i].lat - t.la) * N), 0, N - 1) * N + std::clamp((int)((t.l[i].lon - t.lo) * N), 0, N - 1)].push_back(i);
            for (int ci = 0; ci < N * N; ++ci) {
                const double la = t.la + (ci / N + 0.5) / N, lo = t.lo + (ci % N + 0.5) / N;
                geo::Vec3 e, no, u;
                geo::enu_axes(la, lo, e, no, u);
                const geo::Vec3 O = geo::to_ecef(la, lo, 0), cv = geo::to_ecef(clat, clon, calt) - O;
                fv.x = cv.dot(e); fv.y = cv.dot(u); fv.z = -cv.dot(no);
                fv.n_also = 0;
                if (round_m > 0) {
                    geo::Vec3 ce, cn, cu;
                    geo::enu_axes(clat, clon, ce, cn, cu);
                    const double craft = std::max(40.0, calt - 0.7 * round_m), side = std::max(0.34 * round_m - craft, -0.34 * round_m);
                    auto place = [&](const geo::Vec3& to, double up) { const geo::Vec3 p = cv + cu * (craft - calt + up) + to; return spike::FarView::At{(float)p.dot(e), (float)p.dot(u), (float)-p.dot(no)}; };
                    fv.round = true;
                    if (craft_at[0]) {
                        const geo::Vec3 cr = geo::to_ecef(craft_at[0], craft_at[1], craft_at[2]) - O;
                        const double up = std::min(round_m, std::max(500.0, 14000.0 - craft_at[2])), sd = std::max(0.34 * round_m - craft_at[3], -0.34 * round_m);
                        auto at = [&](const geo::Vec3& to, double h) { const geo::Vec3 p = cr + cu * h + to; return spike::FarView::At{(float)p.dot(e), (float)p.dot(u), (float)-p.dot(no)}; };
                        fv.alpha = (float)alpha * (round_m < 4000 ? 1.25f : round_m < 8000 ? 1.35f : 1.45f);
                        fv.mid = at({0, 0, 0}, 0.5 * (up + sd));
                        fv.also[fv.n_also++] = at({0, 0, 0}, up);
                        fv.also[fv.n_also++] = at({0, 0, 0}, 0);
                        for (const geo::Vec3& to : {ce, ce * -1.0, cn, cn * -1.0}) fv.also[fv.n_also++] = at(to * (0.94 * round_m), sd);
                    } else {
                    fv.alpha = (float)alpha * (round_m < 4000 ? 1.25f : round_m < 8000 ? 1.35f : 1.45f);
                    const geo::Vec3 none{0, 0, 0};
                    fv.mid = place(none, 0.5 * (round_m + side));
                    fv.also[fv.n_also++] = place(none, round_m);
                    fv.also[fv.n_also++] = place(none, 0);
                    for (const geo::Vec3& to : {ce, ce * -1.0, cn, cn * -1.0}) fv.also[fv.n_also++] = place(to * (0.94 * round_m), side);
                    }
                }
                in.clear();
                for (uint32_t i : idx[ci]) {
                    const auto& l = t.l[i];
                    const geo::Vec3 p = geo::to_ecef(l.lat, l.lon, t.g[i] + l.head_m) - O;
                    const float x = (float)p.dot(e), y = (float)p.dot(u), z = (float)-p.dot(no);
                    const double d = std::hypot(x - fv.x, y - fv.y, z - fv.z);
                    // Ours start where X-Plane switches our nearest objects on: 750 m and a piece's radius, times its
                    // object distance setting (1.5 on the measured screenshots).
                    if (d > vis || d < 1600 || (l.far_only && d < 2500)) continue;
                    in.push_back(spike::lamp_light(l, x, y, z, g_xpl));
                }
                fv.ground_mid = (float)ground_mid;
                fv.states = states;
                if (alpha > 0) spike::far_lights(in, fv, res); else res = in;
                held += res.size();
                for (const auto& l : res) {
                    const geo::Vec3 q0{O.x + e.x * l.x + u.x * l.y - no.x * l.z, O.y + e.y * l.x + u.y * l.y - no.y * l.z, O.z + e.z * l.x + u.z * l.y - no.z * l.z};
                    const geo::Vec3 d = q0 - fr.o;
                    const float c[3] = {l.r, l.g, l.b};
                    const size_t v0 = n_view[1];
                    const double dl = std::hypot(l.x - fv.x, l.y - fv.y, l.z - fv.z);
                    const double cd = l.cd_far > 0 && spike::glow_share(dl, ground_mid) > spike::glow_on(l) ? l.cd_far : l.cd;  // the plugin's switch
                    draw(1, {d.dot(fr.e), d.dot(fr.n), d.dot(fr.u)}, cd * bright, c, l.road);
                    const double dd = dl / 1000;
                    if (l.cd_far > 0 && dl > 0.45 * ground_mid && dl < 1.9 * ground_mid) { ++both; both_view += n_view[1] - v0; }
                    by_dist[dd < 10 ? 0 : dd < 21 ? 1 : dd < 40 ? 2 : dd < 80 ? 3 : 4] += n_view[1] - v0;
                }
            }
        }
    }
    if (cf) std::fclose(cf);
    std::printf("X-Plane lamps in view %zu, LumenGrid held %zu, in view %zu; in view up to 10/21/40/80 km and beyond:", n_view[0], held, n_view[1]);
    for (size_t v : by_dist) std::printf(" %zu", v);
    std::printf("\nX-Plane's ground light half gone at %.1f km; lamps near there held in two strengths: %zu, in view %zu\n", ground_mid / 1000, both, both_view);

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
