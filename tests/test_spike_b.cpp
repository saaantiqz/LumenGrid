// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Unit tests: PNG writer, instance orientation math, lamp OBJ generation (path-B spike).
#include "common/png_write.h"
#include "common/xp_orient.h"
#include "lamps/streets.h"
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
#include <set>
#include <sstream>
#include <string>
#include <tuple>

static int g_fail = 0;
#define CHECK(c)                                                                           \
    do {                                                                                   \
        if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; }   \
    } while (0)

using namespace lg;

static std::string slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int main(int argc, char** argv) {
    std::string tmp = argc > 1 ? argv[1] : ".";
    if (tmp.back() != '/' && tmp.back() != '\\') tmp += "/";

    // --- CRC32 known value ("123456789" -> CBF43926)
    const char* s = "123456789";
    CHECK(crc32((const uint8_t*)s, 9) == 0xCBF43926u);

    // --- PNG structure
    uint8_t px[2 * 2 * 4] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    auto png = encode_png_rgba(2, 2, px);
    CHECK(png.size() > 50);
    CHECK(std::memcmp(png.data(), "\x89PNG\r\n\x1a\n", 8) == 0);
    CHECK(std::memcmp(&png[12], "IHDR", 4) == 0);
    CHECK(std::memcmp(&png[png.size() - 8], "IEND", 4) == 0);

    // --- Orientation round trip for many angles
    double worst = 0;
    for (double h = -170; h <= 180; h += 37)
        for (double p = -60; p <= 60; p += 23)
            for (double r = -50; r <= 50; r += 19) {
                orient::HPR a{h, p, r};
                orient::HPR b = orient::decompose(orient::compose(a));
                geo::Mat3 A = orient::compose(a), B = orient::compose(b);
                for (int c = 0; c < 3; ++c)
                    for (int k = 0; k < 3; ++k) worst = std::fmax(worst, std::fabs(A.m[c][k] - B.m[c][k]));
            }
    CHECK(worst < 1e-9);
    // Identity -> zero angles; heading 90 maps OBJ +z (south) to local -x (west)? check sign convention
    orient::HPR z = orient::decompose(orient::compose({0, 0, 0}));
    CHECK(std::fabs(z.heading_deg) < 1e-9 && std::fabs(z.pitch_deg) < 1e-9 && std::fabs(z.roll_deg) < 1e-9);
    {
        // Heading 90 (facing east): the object's north (-z) should point to local east (+x).
        geo::Mat3 R = orient::compose({90, 0, 0});
        geo::Vec3 north_obj{0, 0, -1};
        geo::Vec3 v = R.apply(north_obj);
        CHECK(std::fabs(v.x - 1) < 1e-9 && std::fabs(v.z) < 1e-9);
    }

    // --- Band luminance conserves intensity: L * Y * area == I for the brightest-level, lowest-Y colour
    {
        auto bands = lg::spike::default_bands();
        CHECK(bands.size() == 4);
        float ymin = 1e9f;
        for (auto& c : lg::spike::kColorLin) ymin = std::fmin(ymin, lg::spike::luminance_y(c));
        for (auto& b : bands) {
            double L = lg::spike::band_luminance(14500, b);
            double I = L * ymin * lg::spike::octa_mean_area(b.radius_m) / double(1 << b.thin_shift);
            CHECK(std::fabs(I / (14500 * lg::spike::kLevel[lg::spike::kLevels - 1]) - 1) < 1e-6);
        }
    }

    // --- OBJ files
    std::vector<lg::spike::ObjLamp> lamps;
    for (int i = 0; i < 100; ++i) lamps.push_back({float(i * 40), 8.f, -5.f, uint8_t(i % 3), uint8_t(i % 4), uint16_t(i)});
    CHECK(lg::spike::write_b1_lights_obj(tmp + "t_b1.obj", lamps, 14500));
    {
        std::string t = slurp(tmp + "t_b1.obj");
        CHECK(t.rfind("I\n800\nOBJ\n", 0) == 0);
        size_t n = 0, pos = 0;
        while ((pos = t.find("LIGHT_PARAM spot_params_bb_pm", pos)) != std::string::npos) { ++n; ++pos; }
        CHECK(n == 100);
    }
    auto bands = lg::spike::default_bands();
    CHECK(lg::spike::write_b2_mesh_obj(tmp + "t_b2.obj", lamps, bands[0], 14500) == 100);
    CHECK(lg::spike::write_b2_mesh_obj(tmp + "t_b2_thin.obj", lamps, bands[3], 14500) == 50);  // thin_shift 1 keeps even positions
    {
        std::string t = slurp(tmp + "t_b2.obj");
        CHECK(t.find("POINT_COUNTS 600 0 0 2400") != std::string::npos);
        CHECK(t.find("TRIS 0 2400") != std::string::npos);
        CHECK(t.find("GLOBAL_luminance") != std::string::npos);
        size_t vt = 0, pos = 0;
        while ((pos = t.find("\nVT ", pos)) != std::string::npos) { ++vt; ++pos; }
        CHECK(vt == 600);
        CHECK(t.find("ATTR_LOD 0 2500") != std::string::npos);
        CHECK(t.find("ANIM_hide 0.5 1.5 lumengrid/spike/day") != std::string::npos);
    }
    // A far band must still start its LODs at 0 (X-Plane rule) with a degenerate lead triangle.
    CHECK(lg::spike::write_b2_mesh_obj(tmp + "t_b2_far.obj", lamps, bands[1], 14500) == 100);
    {
        std::string t = slurp(tmp + "t_b2_far.obj");
        CHECK(t.find("POINT_COUNTS 600 0 0 2403") != std::string::npos);
        CHECK(t.find("ATTR_LOD 0 2500\nTRIS 0 3\n") != std::string::npos);
        CHECK(t.find("ATTR_LOD 2500 7000") != std::string::npos);
        CHECK(t.find("TRIS 3 2400") != std::string::npos);
        // lowest vertex of lamp 0 (y=8, r=4.2) sits at lamp height after the lift
        CHECK(t.find("VT 0.0 8.0 -5.0") != std::string::npos);
    }
    CHECK(lg::spike::write_b1_lights_obj(tmp + "t_b1_near.obj", lamps, 14500, 2500));
    CHECK(slurp(tmp + "t_b1_near.obj").find("ATTR_LOD 0 2500\n") != std::string::npos);
    {
        std::vector<lg::spike::LodLevel> lv = {{0, 5000, {{1, 2, 3, 1, 0.5f, 0.2f, 14500}}}, {5000, 15000, {{4, 5, 6, 1, 1, 1, 29000}}}};
        CHECK(lg::spike::write_lod_lights_obj(tmp + "t_lod.obj", lv));
        std::string t = slurp(tmp + "t_lod.obj");
        CHECK(t.find("ATTR_LOD 0 5000\nLIGHT_PARAM spot_params_bb_pm 1.0 2.0 3.0 1.000 0.500 0.200 14500cd 0 0 0 1\n") != std::string::npos);
        CHECK(t.find("ATTR_LOD 5000 15000\n") != std::string::npos);
        CHECK(lg::spike::write_lod_lights_obj(tmp + "t_lodn.obj", lv, "LPS_street_light"));
        CHECK(slurp(tmp + "t_lodn.obj").find("LIGHT_NAMED LPS_street_light 4.0 5.0 6.0\n") != std::string::npos);
    }
    CHECK(lg::spike::write_palette_textures(tmp));
    CHECK(slurp(tmp + "lamp_lit.png").size() > 100);

    // Far carpet: texture, cell choice, light conservation, OBJ text.
    CHECK(lg::spike::write_carpet_texture(tmp));
    CHECK(slurp(tmp + "carpet_lit.png").size() > 100);
    {
        const float* hps = lg::spike::kColorLin[0];
        const float* led4 = lg::spike::kColorLin[2];
        int h, l;
        double extra;
        lg::spike::carpet_cell({0, 0, 0, hps[0], hps[1], hps[2], 14500.0f}, h, l, extra);
        CHECK(h == 0 && extra == 1.0);
        lg::spike::carpet_cell({0, 0, 0, led4[0], led4[1], led4[2], 14500.0f}, h, l, extra);
        CHECK(h == lg::spike::kCarpetHues - 1);
        // Every intensity in range lands on a level within half a step (2^(1/8)) of it.
        for (double cd = lg::spike::kCarpetMinCd; cd <= lg::spike::kCarpetRefCd; cd *= 1.37) {
            lg::spike::carpet_cell({0, 0, 0, 1, 0.5f, 0.2f, (float)cd}, h, l, extra);
            double got = lg::spike::kCarpetRefCd * std::pow(2.0, (l - (lg::spike::kCarpetLevels - 1)) / 4.0);
            CHECK(std::fabs(std::log2(got / cd)) <= 0.126);
        }
        lg::spike::carpet_cell({0, 0, 0, 1, 0.5f, 0.2f, (float)(lg::spike::kCarpetRefCd * 4)}, h, l, extra);
        CHECK(l == lg::spike::kCarpetLevels - 1 && std::fabs(extra - 4.0) < 1e-3);
        // At the physical gain, a top-level dot has the reference intensity.
        double I = lg::spike::carpet_luminance(10.0f) * lg::spike::kCarpetPhysicalGain * lg::spike::luminance_y(hps) * lg::spike::octa_mean_area(10.0);
        CHECK(std::fabs(I / lg::spike::kCarpetRefCd - 1) < 1e-6);
        std::vector<lg::spike::LodLight> dots = {{0, 0, 0, 1, 0.5f, 0.2f, 20000}, {100, 0, 0, 1, 0.8f, 0.6f, 60000}};
        CHECK(lg::spike::write_carpet_obj(tmp + "t_carpet.obj", dots, 5.0f, "lumengrid/spike/gain"));
        std::string t = slurp(tmp + "t_carpet.obj");
        CHECK(t.find("POINT_COUNTS 12 0 0 48") != std::string::npos);
        CHECK(t.find("TEXTURE_LIT carpet_lit.png") != std::string::npos);
        CHECK(t.find("ATTR_LOD 0 200000\nANIM_begin\nANIM_hide -1 0.0005 lumengrid/spike/gain\nATTR_light_level 0 1 lumengrid/spike/gain\nTRIS 0 48\nANIM_end") !=
              std::string::npos);
    }

    // --- dusk groups: every light written once, inside its group's ANIM_hide block; groups roughly even
    {
        std::vector<lg::spike::LodLight> ls;
        for (int i = 0; i < 2000; ++i) ls.push_back({(float)(i % 50) * 31.0f, 8.0f, (float)(i / 50) * 29.0f, 1.0f, 0.8f, 0.6f, 15000.0f});
        int cnt[lg::spike::kDuskGroups] = {};
        for (auto& l : ls) ++cnt[lg::spike::dusk_group(l)];
        for (int c : cnt) CHECK(c > 400 && c < 600);
        CHECK(lg::spike::write_lod_lights_obj_dusk(tmp + "t_dusk.obj", {{750, 1000000, ls}}, "lumengrid/spike/dusk"));
        FILE* f = std::fopen((tmp + "t_dusk.obj").c_str(), "rb");
        std::string txt;
        if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) txt.append(b, n); std::fclose(f); }
        size_t lights = 0, anims = 0;
        for (size_t p = 0; (p = txt.find("LIGHT_PARAM", p)) != std::string::npos; ++p) ++lights;
        for (size_t p = 0; (p = txt.find("ANIM_hide -1", p)) != std::string::npos; ++p) ++anims;
        CHECK(lights == ls.size() && anims == 4);
        CHECK(txt.find("ATTR_LOD 750 1000000") != std::string::npos && txt.find("ANIM_hide -1 0.8750 lumengrid/spike/dusk") != std::string::npos);
    }

    // --- night effects: balanced animation blocks, shares as asked, dimmed copies at the dim factor
    {
        std::vector<lg::spike::LodLight> ls;
        for (int i = 0; i < 6000; ++i) {  // spread over ~37 x 40 km: about 150 districts
            bool sodium = i % 2;
            ls.push_back({(float)(i % 80) * 460.0f, 8.0f, (float)(i / 80) * 540.0f, 1.0f, sodium ? 0.463f : 0.82f, sodium ? 0.176f : 0.64f, 9400.0f});  // side-street brightness (kKindCd[0])
        }
        lg::spike::LightFx fx;
        fx.lat0 = 48.0;
        fx.lon0 = 2.0;
        fx.dusk_dataref = "d";
        fx.night_dataref = "n";
        fx.flicker_dataref = "f";
        fx.night_off = 0.3f;
        fx.night_dim = 0.5f;
        fx.flicker = true;
        lg::spike::FxCounts fc;
        {   // a near gap gets a lead LOD from 0, so X-Plane keeps the lights hidden up close
            CHECK(lg::spike::write_lights_fx(tmp + "t_lead.obj", {{750, 1000000, ls}}, fx));
            FILE* g = std::fopen((tmp + "t_lead.obj").c_str(), "rb");
            std::string t2;
            if (g) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, g)) > 0) t2.append(b, n); std::fclose(g); }
            CHECK(t2.find("ATTR_LOD 0 750\nTRIS 0 3") != std::string::npos && t2.find("ATTR_LOD 750 1000000") != std::string::npos);
            CHECK(t2.find("POINT_COUNTS 3 0 0 3") != std::string::npos);
        }
        CHECK(lg::spike::write_lights_fx(tmp + "t_fx.obj", {{0, 1000000, ls}}, fx, &fc));
        CHECK(fc.lights == ls.size());
        CHECK(fc.night_off > 1000 && fc.night_off < 2600);                // ~30 % of the districts
        CHECK(fc.dimmed > 900 && fc.dimmed < 1700);                       // ~50 % of the LED lights not switched off
        {   // whole districts: two lamps 40 m apart (same district) share their state, far more often than chance
            std::vector<lg::spike::LodLight> pairs;
            for (int i = 0; i < 400; ++i) {
                const float x = 1000.0f + (i % 20) * 3000.0f, z = 1000.0f + (i / 20) * 3000.0f;
                pairs.push_back({x, 8, z, 1, 0.82f, 0.64f, 9400});
                pairs.push_back({x + 40, 8, z, 1, 0.82f, 0.64f, 9400});
            }
            lg::spike::LightFx f2 = fx;
            f2.night_dim = 0;
            f2.flicker = false;
            f2.night_state = 1;
            lg::spike::FxCounts c2;
            CHECK(lg::spike::write_lights_fx(tmp + "t_dist.obj", {{0, 1000000, pairs}}, f2, &c2));
            CHECK(c2.night_off > 100 && c2.night_off < 700);
        }
        CHECK(fc.flicker >= 5 && fc.flicker <= 25);                       // ~3000/300 + 3000/1000
        FILE* f = std::fopen((tmp + "t_fx.obj").c_str(), "rb");
        std::string txt;
        if (f) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) txt.append(b, n); std::fclose(f); }
        auto count = [&](const char* w) { size_t c = 0; for (size_t p = 0; (p = txt.find(w, p)) != std::string::npos; ++p) ++c; return c; };
        CHECK(count("ANIM_begin") == count("ANIM_end"));
        CHECK(count("LIGHT_PARAM") == ls.size() + fc.dimmed);
        CHECK(count("ATTR_LOD 0 ") == 1);  // starts at 0 (X-Plane's rule)
        CHECK(count("4700cd") >= fc.dimmed);                              // dimmed copies at half intensity
        CHECK(count(" 0 1 0 0.25") > 0 && count(" 0 1 0 0.70") > 0);       // LED aimed narrower than sodium (when aim is on)
    }

    // --- light classes: late at night the traffic and house classes thin out everywhere (no council policy needed),
    // lamps do not.
    {
        std::vector<lg::spike::LodLight> many;
        for (int i = 0; i < 3000; ++i) {
            uint8_t cls = (uint8_t)(i % 3);
            many.push_back({(float)(i % 60) * 41.0f, 3.0f, (float)(i / 60) * 37.0f, 1.0f, 0.62f, 0.30f, 3000.0f, 1, cls});
        }
        lg::spike::LightFx fx;
        fx.night_dataref = "n";
        fx.cls_night_off[1] = 0.65f;
        fx.cls_night_off[2] = 0.5f;
        lg::spike::FxCounts fc;
        CHECK(lg::spike::write_lights_fx(tmp + "t_cls.obj", {{0, 100000, many}}, fx, &fc));
        CHECK(fc.night_off > 450 + 550 && fc.night_off < 650 + 750);  // ~65 % of 1000 cars + ~50 % of 1000 houses
        CHECK(fc.flicker == 0 && fc.dimmed == 0);
    }

    // --- the far look (far_look.h, docs/07): which lamps of a city are drawn from where
    {
        using namespace lg::spike;
        // A 12.8 x 12.8 km town: a side street every 100 m both ways, a lamp every 33 m, every 16th a main road, every 64th a
        // motorway; streets ranked and lamps numbered as lamps/streets.cpp does (the town goes on around it).
        auto low = [](int v, int most) { int k = 0; while (k < most && !(v >> k & 1)) ++k; return k; };  // trailing zeros
        std::vector<LodLight> town;
        std::vector<int> street;  // of each light
        for (int ns = 0; ns < 2; ++ns)
            for (int s = 0; s < 128; ++s) {
                const int rank = low(s ^ 21, 7), road = s % 64 == 32 ? 3 : s % 16 == 8 ? 2 : 1;
                for (int i = 0; i < 384; ++i) {
                    const float a = s * 100.0f - 6400, b = i * 33.3f - 6400;
                    LodLight l{ns ? a : b, 8, ns ? b : a, 1, 0.8f, 0.6f, 10000};
                    l.road = (uint8_t)road;
                    l.dir = ns ? 0 : 128;  // bearing 0 or 90 degrees
                    l.step = (uint8_t)(1 + low(i ^ 11, 9));
                    l.gap = lg::lamps::gap_code(road == 3 ? 6400.0 * (1 + s / 64) : road == 2 ? 1600.0 * (1 << (s / 16 % 4)) : 100.0 * (1 << rank));
                    l.block = lg::lamps::gap_code(100);
                    l.rnd = (uint8_t)(i * 37 + s * 11);
                    town.push_back(l);
                    street.push_back(ns * 128 + s);
                }
            }
        auto at = [&](double km, double h, double bearing, const std::vector<LodLight>& in) {
            FarView v;
            v.x = km * 1000 * std::sin(bearing); v.z = -km * 1000 * std::cos(bearing); v.y = h;
            std::vector<LodLight> o;
            far_lights(in, v, o);
            return o;
        };
        auto key = [](const LodLight& l) { return ((int64_t)std::lround(l.x * 10) << 32) ^ (uint32_t)std::lround(l.z * 10); };
        std::map<int64_t, size_t> where;
        for (size_t i = 0; i < town.size(); ++i) where[key(town[i])] = i;
        {   // near: every lamp, exactly as it is
            std::vector<LodLight> near_by;
            for (const auto& l : town) if (std::hypot(l.x, l.z) < 1500) near_by.push_back(l);
            auto o = at(3, 800, 0.4, near_by);
            CHECK(o.size() == near_by.size());
            bool same = o.size() == near_by.size();
            for (size_t i = 0; same && i < o.size(); ++i) same = o[i].x == near_by[i].x && o[i].z == near_by[i].z && o[i].cd == near_by[i].cd && std::fabs(o[i].g - near_by[i].g) < 0.02f;
            CHECK(same);
        }
        size_t last = town.size() + 1;
        for (double km : {25.0, 45.0, 80.0, 150.0}) {
            auto o = at(km, 3000, 0.5, town);
            CHECK(o.size() < last && o.size() > 100);  // fewer and fewer, never none
            last = o.size();
            // Only real lamps, in their real places; and what is left of a street is evenly spaced: a line, not
            // scattered dots.
            std::map<int, std::vector<float>> on;
            std::map<int, float> strongest;
            for (const auto& l : o) { auto it = where.find(key(l)); if (it != where.end()) { float& m = strongest[street[it->second]]; m = std::max(m, l.cd); } }
            bool real = true;
            int cls[4] = {}, had[4] = {};
            for (const auto& l : o) {
                auto it = where.find(key(l));
                real = real && it != where.end();
                if (it != where.end() && l.cd > 0.5f * strongest[street[it->second]]) on[street[it->second]].push_back(l.dir ? l.x : l.z);
            }
            CHECK(real);
            size_t lines = 0, lamps_on = 0;
            for (auto& [s, pos] : on) {
                std::sort(pos.begin(), pos.end());
                lamps_on += pos.size();
                float most = 0;
                for (size_t i = 1; i < pos.size(); ++i) most = std::max(most, pos[i] - pos[i - 1]);
                const float mean = pos.size() > 1 ? (pos.back() - pos.front()) / (pos.size() - 1) : 1e9f;
                if (pos.size() >= 4 && most < 2.6f * mean) lines += pos.size();  // (its far end may be gone already)
            }
            CHECK(lines > lamps_on * 0.97);
            // The important roads are the ones that stay.
            for (int s = 0; s < 256; ++s) { const int r = s % 64 == 32 ? 3 : s % 16 == 8 ? 2 : 1; ++had[r]; cls[r] += on.count(s) != 0; }
            CHECK(cls[3] == had[3] && cls[2] * had[1] >= cls[1] * had[2]);
        }
        // No step anywhere: from 5 to 200 km the light a town sends (as X-Plane shows it) changes smoothly, and a lamp's
        // own brightness never jumps from one view to one 5 % further.
        {
            auto shown = [](const std::vector<LodLight>& o) { double s = 0; for (const auto& l : o) s += std::pow(l.cd, 0.55); return s; };
            double prev = 0;
            float jump = 0;
            std::map<int64_t, float> before;
            for (double km = 7; km < 200; km *= 1.05) {
                auto o = at(km, 2300, 0.7, town);
                const double s = shown(o);
                CHECK(prev == 0 || (s / prev > 0.82 && s / prev < 1.05));
                prev = s;
                std::map<int64_t, float> now;
                const float seen = (float)std::pow(13.0 / km, 1.1);  // a lamp of 10,000 cd at 13 km: 1 (dots go with (cd / km^2)^0.55)
                for (const auto& l : o) now[key(l)] = std::pow(l.cd / 10000.0f, 0.55f);
                if (km > 13) for (const auto& [k, b] : now) { auto it = before.find(k); const float was = it == before.end() ? 0.0f : it->second; jump = std::max(jump, (b - was) * seen); }
                before.swap(now);
            }
            CHECK(jump < 0.5f);
        }
        // The same lamps whatever piece they are in, and none missing from a piece that keeps only what KeepRule says.
        {
            const double from = 30000;
            const QualitySpec finest = quality_spec(3);
            KeepRule rule(from, finest.alpha, finest.rows);
            std::vector<LodLight> kept;
            for (const auto& l : town) if (rule.keep(l)) kept.push_back(l);
            CHECK(kept.size() < town.size() * 0.8);
            for (int q = 0; q < 4; ++q)
                for (double h : {200.0, 2300.0, 6000.0, 11000.0, 13500.0})
                    for (double b = 0.1 * q; b < 3.1; b += 0.8) {
                        FarView v;
                        const double ground = std::sqrt((from + 9200) * (from + 9200) - h * h);  // every lamp at least 30 km away
                        v.x = ground * std::sin(b); v.z = -ground * std::cos(b); v.y = h;
                        v.alpha = quality_spec(q).alpha; v.rows = quality_spec(q).rows;
                        std::vector<LodLight> a, k;
                        far_lights(town, v, a);
                        far_lights(kept, v, k);
                        CHECK(a.size() == k.size());
                    }
            std::vector<LodLight> moved = town;
            for (auto& l : moved) { l.x += 5000; l.z -= 2000; }
            FarView v, w;
            v.x = 40000; v.y = 2000; v.z = 9000;
            w = v; w.x += 5000; w.z -= 2000;
            std::vector<LodLight> a, m;
            far_lights(town, v, a);
            far_lights(moved, w, m);
            bool same = a.size() == m.size();
            for (size_t i = 0; same && i < a.size(); ++i) same = std::fabs(a[i].cd - m[i].cd) < 5 && dusk_group(a[i]) == dusk_group(m[i]);
            CHECK(same);  // and the same switch-on group
            // A big piece reads the lamps of its small pieces: same places, seen from its own origin.
            auto part = [&](double la, double lo, double h, float x, float z) {
                auto p = std::make_shared<PieceSrc>();
                p->lat = la; p->lon = lo; p->h = h;
                LodLight l{x, 5, z, 1, 0.8f, 0.6f, 9000};
                l.step = 3; l.rnd = 99;
                p->own = pack_lights({l, l});
                return p;
            };
            PieceSrc big;
            big.lat = 34.05; big.lon = -118.2; big.h = 80;
            big.parts = {part(34.05, -118.2, 100, 30, -40), part(34.08, -118.15, 60, 0, 0)};
            auto all = piece_lights(big);
            CHECK(all.size() == 4 && std::fabs(all[0].x - 30) < 0.1f && std::fabs(all[0].y - 25) < 0.3f && std::fabs(all[0].z + 40) < 0.1f && all[3].rnd == 99);
            CHECK(std::fabs(all[2].x - 0.05 * 111320 * std::cos(34.08 * 0.0174533)) < 20 && std::fabs(all[2].z + 0.03 * 110900) < 20 && all[2].y < -15 && all[2].y > -25);
        }
        // When a file is written again: never for a piece close by or a camera that has not moved, always after a big move.
        {
            FarView a, b;
            a.x = 30000; a.y = 2000;
            auto change = [](const FarView& w, const FarView& n) { return view_change(w, n); };
            CHECK(change(a, a).more == 0 && change(a, a).less == 0);
            b = a; b.x *= 1.04;
            CHECK(change(a, b).more < kViewMore && change(a, b).less < kViewMore);
            b = a; b.x *= 1.6;  // further away: fewer lamps are enough, and back again they are missing
            CHECK(change(a, b).more == 0 && change(a, b).less > kViewMore && change(b, a).more > kViewMore);
            b = a; b.y *= 2;  // higher: more streets apart from each other
            CHECK(change(a, b).more > kViewMore);
            a.x = 3000; a.y = 600; b = a; b.z = 2500;
            CHECK(change(a, b).more == 0 && change(a, b).less == 0);
        }
        // A piece written for a whole round of an outside view: it has every lamp each of the places wants, and does not
        // depend on where the camera is in it. Written for one place only, it lacks lamps from the others.
        {
            std::vector<LodLight> in;
            for (int row = 0; row < 40; ++row)
                for (int i = 0; i < 120; ++i) {
                    LodLight l{};
                    l.x = (float)(row % 2 ? i * 33 : row * 50); l.z = (float)(row % 2 ? row * 50 : i * 33); l.y = 9;
                    l.r = l.g = l.b = 1; l.cd = 9000; l.cls = kClsStreet; l.road = 1; l.dir = (uint8_t)(row % 2 ? 128 : 0);
                    l.step = (uint8_t)(1 + (i ^ 11) % 9); l.gap = lamps::gap_code(100.0 * (1 << (row / 2) % 6)); l.block = lamps::gap_code(100);
                    l.rnd = (uint8_t)(1 + i);
                    in.push_back(l);
                }
            FarView r;
            r.round = true;
            const FarView::At places[] = {{25000, 7500, 0}, {25000, 40, 0}, {18000, 2500, 0}, {32000, 2500, 0}, {25000, 2500, 7000}, {25000, 2500, -7000}};
            for (const auto& p : places) r.also[r.n_also++] = p;
            r.mid = {25000, 5000, 0};
            r.x = 25000; r.y = 800;
            std::vector<LodLight> all, one, again;
            far_lights(in, r, all);
            size_t fewer = 0;
            for (const auto& p : places) {
                FarView v;
                v.x = p.x; v.y = p.y; v.z = p.z;
                far_lights(in, v, one);
                std::set<std::pair<float, float>> has;
                for (const auto& l : all) has.insert({l.x, l.z});
                for (const auto& l : one) CHECK(has.count({l.x, l.z}));
                fewer += one.size() < all.size();
                CHECK(view_change(r, v).more < 1e-3f);
            }
            CHECK(fewer >= 4);
            FarView below, above;
            below.x = 25000; below.y = 40; above.x = 25000; above.y = 7500;
            CHECK(view_change(below, above).more > kViewMore && view_change(below, r).more > kViewMore);
            FarView moved = r;
            moved.x = 21000; moved.y = 6000; moved.z = 3000;
            CHECK(view_change(r, moved).more == 0 && view_change(r, moved).less == 0);
            moved.states = r.states = kGlowNear | kGlowFar;
            far_lights(in, r, all);
            far_lights(in, moved, again);
            CHECK(all.size() == again.size() && !all.empty() && all.size() < in.size());
        }
        // Every lamp is written at its real place, from wherever it is looked at.
        {
            std::set<std::tuple<float, float, float>> real;
            for (const auto& l : town) real.insert({l.x, l.y, l.z});
            for (double h : {60.0, 900.0, 1514.0, 8250.0})
                for (double km : {2.0, 6.0, 12.0, 20.0}) {
                    FarView v;
                    v.x = 600 * km; v.z = -800 * km; v.y = h;
                    v.states = kGlowNear | kGlowFar;
                    std::vector<LodLight> a;
                    far_lights(town, v, a);
                    CHECK(!a.empty());
                    for (const auto& l : a) CHECK(real.count({l.x, l.y, l.z}));
                }
        }
        // The glow (far_look.h). Where X-Plane's ground light ends depends on the view: measured on three pictures.
        {
            CHECK(std::fabs(ground_light_mid(73.0) - 13550) < 250 && std::fabs(ground_light_mid(82.98) - 12350) < 250 && std::fabs(ground_light_mid(72.06) - 14000) < 450);
            CHECK(ground_light_mid(0) <= 50000 && ground_light_mid(179) >= 5000);
            // X-Plane's ground light and ours add up to the same on both sides of the line and across it.
            for (double fov : {60.0, 73.0, 83.0, 100.0})
                for (double h : {5000.0, 8200.0, 11400.0}) {
                    const double mid = ground_light_mid(fov);
                    for (double d = std::max(h + 200, 0.6 * mid); d < 1.4 * mid; d += 100) {
                        const float down = (float)(h / d), p = glow_share(d, mid), lit = 2.5f * down * (1 - p) * std::clamp((down - 0.08f) / 0.3f, 0.0f, 1.0f);
                        const float all = glow_near(d, down) * (1 - p) + lit + glow_far(d, down) * p, want = glow_near(d, down) + 2.6f * down * std::clamp((down - 0.08f) / 0.3f, 0.0f, 1.0f);
                        CHECK(all > 0.87f * want && all < 1.13f * want);
                    }
                }
            CHECK(glow_near(4500, 0.3f) == 1.0f);  // the lights of the nearer pieces have none: no edge between them
            for (double d = 4500; d < 150000; d *= 1.05) CHECK(glow_near(d, (float)(1514 / d)) >= 1.0f && glow_far(d, (float)(1514 / d)) < 2.0f);
            // A piece holds what it needs long before it needs it, and is not written again for nothing.
            const double mid = 13000;
            for (double d = 4000; d < 60000; d += 250) {
                const uint8_t s = glow_states(d, d + 1500, mid);
                CHECK(s != 0 && !glow_outdated(s, d, d + 1500, mid) && !glow_outdated(s, d * 0.97, d * 0.97 + 1500, mid) && !glow_outdated(s, d * 1.03, d * 1.03 + 1500, mid));
                if (glow_share(d + 1500, mid) > 0) CHECK(s & kGlowFar);
                if (glow_share(d, mid) < 1) CHECK(s & kGlowNear);
                for (double e = 4000; e < 60000; e += 500)  // the camera went on: a lamp is missed only after the piece was asked for again
                    CHECK(glow_outdated(s, e, e + 1500, mid) || ((glow_share(e + 1500, mid) <= 0 || (s & kGlowFar)) && (glow_share(e, mid) >= 1 || (s & kGlowNear))));
            }
            // The same lamps in both strengths, and what they come to at a distance is what a piece without them has.
            FarView v;
            v.x = 9000; v.y = 9500; v.z = -3000;
            std::vector<LodLight> both, near_only, far_only;
            v.states = kGlowNear | kGlowFar; far_lights(town, v, both);
            v.states = kGlowNear; far_lights(town, v, near_only);
            v.states = kGlowFar; far_lights(town, v, far_only);
            bool same = both.size() == near_only.size() && both.size() == far_only.size();
            for (size_t i = 0; same && i < both.size(); ++i)
                same = std::fabs(both[i].cd / near_only[i].cd - 1) < 1e-3f && std::fabs(both[i].cd_far / far_only[i].cd - 1) < 1e-3f && near_only[i].cd_far == 0 && both[i].cd_far > both[i].cd;
            CHECK(same);

            // The file: at any glow and at any step of a dissolve every lamp is shown exactly once, in one strength; the
            // share in the far strength follows the corners smoothly, and neighbours agree along their common edge.
            LightFx fx;
            fx.dusk_dataref = "t/dusk"; fx.night_dataref = "t/night"; fx.aim = false; fx.night_dim = 0.3f;
            const char* names[4] = {"t/g0", "t/g1", "t/g2", "t/g3"};
            for (int i = 0; i < 4; ++i) fx.glow_dataref[i] = names[i];
            const float box[4] = {-6400, 6400, -6400, 6400};
            for (int i = 0; i < 4; ++i) fx.box[i] = box[i];
            CHECK(write_lights_fx("glow_test.obj", {{0, 1000000, both}}, fx));
            struct Hide { float a, b; std::string ref; };
            struct Lamp { float x, z, cd; std::vector<Hide> hide; };
            std::vector<Lamp> lamps;
            {
                std::ifstream f("glow_test.obj");
                std::string line;
                std::vector<std::vector<Hide>> stack;
                while (std::getline(f, line)) {
                    std::istringstream is(line);
                    std::string w, name;
                    is >> w;
                    if (w == "ANIM_begin") stack.push_back({});
                    else if (w == "ANIM_end") stack.pop_back();
                    else if (w == "ANIM_hide") { Hide h; is >> h.a >> h.b >> h.ref; stack.back().push_back(h); }
                    else if (w == "LIGHT_PARAM") {
                        Lamp l; float y, r, g, b;
                        std::string cd;  // "9000cd": Apple's C++ library takes the c and the d for hex digits when it reads a float, and gives 0
                        is >> name >> l.x >> y >> l.z >> r >> g >> b >> cd;
                        l.cd = std::strtof(cd.c_str(), nullptr);
                        CHECK(is && l.cd > 0);
                        for (auto& s : stack) l.hide.insert(l.hide.end(), s.begin(), s.end());
                        lamps.push_back(l);
                    }
                }
                CHECK(stack.empty());
            }
            std::remove("glow_test.obj");
            auto shown = [&](float dusk, float night, const float* g) {
                std::map<int64_t, std::pair<int, float>> on;
                for (const Lamp& l : lamps) {
                    bool hide = false;
                    for (const Hide& h : l.hide) {
                        const float x = h.ref == "t/dusk" ? dusk : h.ref == "t/night" ? night : g[h.ref[3] - '0'];
                        hide = hide || (x >= h.a && x <= h.b);
                    }
                    if (!hide) { auto& o = on[((int64_t)std::lround(l.x * 10) << 32) ^ (uint32_t)std::lround(l.z * 10)]; ++o.first; o.second = l.cd; }
                }
                return on;
            };
            std::map<int64_t, int> places;
            std::map<int64_t, float> weak;
            for (const auto& l : both) { ++places[key(l)]; weak[key(l)] = l.cd; }
            const float quarter[5][4] = {{0, 0, 0, 0}, {1, 1, 1, 1}, {0.5f, 0.5f, 0.5f, 0.5f}, {0, 1, 0, 1}, {0.25f, 0.5f, 0.75f, 1}};
            for (const auto& g : quarter)
                for (float night : {0.0f, 1.0f}) {
                    auto all = shown(1, night, g);
                    bool once = all.size() == places.size();
                    for (const auto& [k, n] : all) once = once && n.first == places[k];
                    CHECK(once);
                    for (int s = 1; s < 4; ++s) {  // a new file coming in, an old one leaving
                        auto in = shown(s / 4.0f, night, g), out = shown(kLeaving + s / 4.0f, night, g);
                        bool one = in.size() + out.size() == places.size();
                        for (const auto& [k, n] : in) one = one && !out.count(k);
                        CHECK(one);
                    }
                }
            auto share = [&](const float* g, float x0, float x1) {
                size_t n = 0, far_on = 0;
                for (const auto& [k, o] : shown(1, 0, g)) {
                    const float x = (float)(int32_t)(k >> 32) / 10;  // (z's sign borrows at most one step: 0.1 m)
                    if (x < x0 || x > x1) continue;
                    ++n; far_on += o.second > 1.02f * weak[k];
                }
                return (double)far_on / n;
            };
            const int failed = g_fail;
            const double none = share(quarter[0], -7000, 7000), full = share(quarter[1], -7000, 7000), half = share(quarter[2], -7000, 7000);
            CHECK(none == 0 && full > 0.95);
            CHECK(std::fabs(half - 0.5) < 0.08);
            const double w = share(quarter[3], -6400, -5400), m = share(quarter[3], -500, 500), e = share(quarter[3], 5400, 6400);  // west 0, east 1
            CHECK(w < 0.12 && e > 0.85 && std::fabs(m - 0.5) < 0.12);
            if (g_fail != failed || std::getenv("LG_VALUES"))
                std::printf("share in the far strength: quarter[0] %.4f (0), quarter[1] %.4f (over 0.95), quarter[2] %.4f (0.42 to 0.58), w %.4f (under 0.12), e %.4f (over 0.85), m %.4f (0.38 to 0.62); the first lamp in the file reads %.0f cd\n",
                            none, full, half, w, e, m, lamps.empty() ? -1.0f : lamps[0].cd);
        }
        // Each quality step draws more than the one below.
        size_t n[4];
        for (int q = 0; q < 4; ++q) {
            FarView v;
            v.x = 35000; v.y = 2500; v.z = 12000; v.alpha = quality_spec(q).alpha; v.rows = quality_spec(q).rows;
            std::vector<LodLight> o;
            far_lights(town, v, o);
            n[q] = o.size();
        }
        CHECK(n[0] < n[1] && n[1] < n[2] && n[2] < n[3]);
        // A placed lamp as a light: X-Plane's colour and intensity where it copies one of X-Plane's lamps.
        {
            XpLight table[lg::lamps::kNumXpLights];
            table[2] = {{0.6f, 0.8f, 1.0f}, 8000};
            lg::lamps::RoadLamp r{34.1, -118.2, 9, 0, 0, (uint8_t)(2 << 2 | 1), 0, 1, 10, 3, 40, 20};
            LodLight l = lamp_light(r, 1, 2, 3, table);
            CHECK(l.b == 1.0f && std::fabs(l.cd - 10000) < 1 && l.road == 1 && l.step == 3 && l.gap == 40 && l.pal == 0 && l.cls == kClsStreet);
            r.kind = 1; r.road = 2;
            CHECK(lamp_light(r, 1, 2, 3, table).cd > 15000);  // a main road is never dimmer than a real one
            r.level = 1;
            CHECK(lamp_light(r, 1, 2, 3, table).r == 1.0f && lamp_light(r, 1, 2, 3, table).rnd == l.rnd);
        }
    }
    // --- packed lights (12 bytes): positions, colour, intensity and counts survive the round trip
    {
        std::vector<lg::spike::LodLight> ls = {{-12000.5f, 812.25f, 9000.0f, 1, 0.463f, 0.176f, 7500, 1, 3, 2, 77, 4, 90, 31, 7, 200},
                                               {35.2f, -40.0f, -11999, 0.62f, 0.07f, 1, 80000, 0, 1, 1, 255, 0, 0, 255, 2, 1}};
        auto p = lg::spike::pack_lights(ls);
        auto u = lg::spike::unpack_lights(p);
        CHECK(sizeof(lg::spike::PackedLight) == 12 && u.size() == 2);
        bool ok = true;
        for (size_t i = 0; i < 2; ++i)
            ok = ok && std::fabs(u[i].x - ls[i].x) < 0.3f && std::fabs(u[i].z - ls[i].z) < 0.3f && std::fabs(u[i].y - ls[i].y) < 0.13f &&
                 std::fabs(u[i].g - ls[i].g) < 0.003f && std::fabs(u[i].cd / ls[i].cd - 1) < 0.025f && u[i].cls == ls[i].cls && u[i].far_only == ls[i].far_only &&
                 u[i].road == ls[i].road && u[i].dir == ls[i].dir && u[i].step == ls[i].step && u[i].gap == ls[i].gap && u[i].block == ls[i].block &&
                 u[i].pal == ls[i].pal && u[i].rnd == ls[i].rnd;
        CHECK(ok);
        // More kinds of light than one byte can number: each comes back as if it had been packed alone.
        std::vector<lg::spike::LodLight> many;
        for (int i = 0; i < 4000; ++i) {
            const int k = i * 7 % 1000;
            many.push_back({(float)i, (float)(i % 9), (float)-i, (k % 10) / 9.0f, (k / 10 % 10) / 9.0f, 1, 100.0f + 90 * (k / 100), (uint8_t)(k & 1), (uint8_t)(k % 4), (uint8_t)(k % 3), (uint8_t)i, 1, 2, 3, (uint8_t)(k % 8), (uint8_t)(i >> 3)});
        }
        p = lg::spike::pack_lights(many);
        u = lg::spike::unpack_lights(p);
        CHECK(p.kinds.size() > 256 && p.more.size() == many.size() && u.size() == many.size());
        ok = true;
        for (size_t i = 0; i < u.size(); ++i) {
            const auto one = lg::spike::unpack_lights(lg::spike::pack_lights({many[i]}))[0];
            ok = ok && std::fabs(u[i].x - many[i].x) < 0.3f && u[i].r == one.r && u[i].g == one.g && u[i].b == one.b && u[i].cd == one.cd && u[i].cls == one.cls &&
                 u[i].far_only == one.far_only && u[i].road == one.road && u[i].pal == one.pal && u[i].rnd == many[i].rnd && u[i].dir == many[i].dir;
        }
        CHECK(ok);
    }
    // --- 1.2 late-night state in the file: no hidden copies, no night animation
    {
        std::vector<lg::spike::LodLight> led;  // LED lamps (blue >= 0.3) under 13,000 cd
        for (int i = 0; i < 2000; ++i) led.push_back({(float)(i % 50) * 7.0f, 0, (float)(i / 50) * 7.0f, 1, 0.9f, 0.8f, 9000});
        lg::spike::LightFx fx;
        fx.dusk_dataref = "lumengrid/dusk";
        fx.night_dataref = "lumengrid/night";
        fx.night_off = 0.2f;
        fx.night_dim = 0.5f;
        fx.aim = false;
        lg::spike::FxCounts dyn, eve, late;
        CHECK(lg::spike::write_lights_fx(tmp + "t_dyn.obj", {{0, 100000, led}}, fx, &dyn));
        fx.night_dataref = nullptr;
        fx.night_state = 0;
        CHECK(lg::spike::write_lights_fx(tmp + "t_eve.obj", {{0, 100000, led}}, fx, &eve));
        fx.night_state = 1;
        CHECK(lg::spike::write_lights_fx(tmp + "t_late.obj", {{0, 100000, led}}, fx, &late));
        auto count = [&](const std::string& f, const char* what) {
            std::string t = slurp(f);
            size_t n = 0;
            for (size_t p = t.find(what); p != std::string::npos; p = t.find(what, p + 1)) ++n;
            return n;
        };
        const size_t ndyn = count(tmp + "t_dyn.obj", "LIGHT_PARAM"), neve = count(tmp + "t_eve.obj", "LIGHT_PARAM"),
                     nlate = count(tmp + "t_late.obj", "LIGHT_PARAM");
        CHECK(neve == 2000);                          // evening: every lamp once
        {   // Dissolve: at every step each group is shown by exactly one of the file coming in and the one going.
            const std::string txt = slurp(tmp + "t_eve.obj");
            std::vector<std::vector<std::pair<double, double>>> groups;
            for (size_t p = 0; (p = txt.find("ANIM_begin", p)) != std::string::npos; ++p) {
                std::vector<std::pair<double, double>> hides;
                size_t q = txt.find('\n', p) + 1;
                double a = 0, b = 0;
                while (std::sscanf(txt.c_str() + q, "ANIM_hide %lf %lf lumengrid/dusk", &a, &b) == 2) { hides.push_back({a, b}); q = txt.find('\n', q) + 1; }
                groups.push_back(hides);
            }
            auto shown = [](const std::vector<std::pair<double, double>>& h, double v) { for (auto [a, b] : h) if (v >= a && v <= b) return false; return true; };
            CHECK(groups.size() == (size_t)lg::spike::kDuskGroups);
            for (int s = 0; s <= 4; ++s)
                for (auto& g : groups) CHECK(g.size() == 2 && shown(g, s / 4.0) != shown(g, lg::spike::kLeaving + s / 4.0));
            for (auto& g : groups) CHECK(shown(g, 1.0) && !shown(g, 0.0) && shown(g, lg::spike::kLeaving));
        }
        CHECK(ndyn == 2000 + dyn.dimmed);             // dynamic: dimmed lamps stored twice
        CHECK(nlate == 2000 - late.night_off);        // late: part-night lamps left out
        CHECK(eve.night_off == late.night_off && eve.dimmed == late.dimmed && late.dimmed > 600);
        CHECK(count(tmp + "t_eve.obj", "lumengrid/night") == 0 && count(tmp + "t_dyn.obj", "lumengrid/night") > 0);
        CHECK(count(tmp + "t_late.obj", " 4500cd ") > 600);  // dimmed lamps written at half intensity
    }

    std::printf(g_fail ? "spike_b: %d failures\n" : "spike_b: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
