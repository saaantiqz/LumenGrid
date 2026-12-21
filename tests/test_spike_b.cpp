// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Unit tests: PNG writer, instance orientation math, lamp OBJ generation (path-B spike).
#include "common/png_write.h"
#include "common/xp_orient.h"
#include "spike/lamp_obj.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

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
    {
        // two lamps 10 m apart merge in a 30 m cell; light is conserved; a far lamp stays separate
        std::vector<lg::spike::SrcLamp> src = {{0, 8, 0, 0, 0, 14500}, {10, 8, 0, 2, 0, 14500}, {100, 8, 0, 2, 0, 14500}};
        auto lv = lg::spike::build_lod_levels(src, {{0, 5000, 0}, {5000, 15000, 30}});
        CHECK(lv.size() == 2 && lv[0].lights.size() == 3 && lv[1].lights.size() == 2);
        if (lv.size() == 2 && lv[1].lights.size() == 2) {
            const auto& m = lv[1].lights[0];
            CHECK(std::fabs(m.x - 5.0f) < 1e-3);
            CHECK(std::fabs(m.r - 1.0f) < 1e-6);
            // summed linear light per channel: red = 14500 + 14500 = 29000
            CHECK(std::fabs(m.cd * m.r - 29000.0f) < 1.0f);
            CHECK(std::fabs(m.cd * m.g - 14500.0f * (lg::spike::kColorLin[0][1] + lg::spike::kColorLin[2][1])) < 1.0f);
        }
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

    // --- merge_lights: light is conserved and merging twice equals merging once at the coarser cell
    {
        std::vector<lg::spike::SrcLamp> src;
        for (int i = 0; i < 400; ++i)
            src.push_back({(float)((i * 37) % 1000), 5.0f, (float)((i * 91) % 1000), (uint8_t)(i % 3), (uint8_t)(i % 4), 10000.0f + 50.0f * (i % 7)});
        auto fine = lg::spike::build_lod_levels(src, {{0, 0, 60}})[0].lights;
        auto direct = lg::spike::build_lod_levels(src, {{0, 0, 300}})[0].lights;
        auto twice = lg::spike::merge_lights(fine, 300);
        auto total = [](const std::vector<lg::spike::LodLight>& v) { double r = 0, g = 0, b = 0; for (auto& l : v) { r += l.r * l.cd; g += l.g * l.cd; b += l.b * l.cd; } return std::vector<double>{r, g, b}; };
        auto t1 = total(fine), t2 = total(twice), t3 = total(direct);
        for (int k = 0; k < 3; ++k) CHECK(std::fabs(t1[k] - t2[k]) < 1e-3 * t1[k] && std::fabs(t3[k] - t2[k]) < 1e-3 * t3[k]);
        CHECK(twice.size() == direct.size());
        CHECK(lg::spike::merge_lights(fine, 0).size() == fine.size());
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

    // --- light classes: a lamp, a car and a house in one merge cell stay three lights; late at night the
    // traffic and house classes thin out everywhere (no council policy needed), lamps do not.
    {
        std::vector<lg::spike::SrcLamp> src = {{1, 8, 1, 2, 0, 9000, 1, 0}, {2, 1, 2, 4, 0, 3600, 1, 1}, {3, 3, 3, 6, 0, 1300, 1, 2}};
        auto lv = lg::spike::build_lod_levels(src, {{0, 1000, 50}});
        CHECK(lv.size() == 1 && lv[0].lights.size() == 3);
        auto again = lg::spike::merge_lights(lv[0].lights, 60);
        CHECK(again.size() == 3);
        CHECK(lg::spike::merge_lights(lv[0].lights, 400).size() == 1);  // far bands merge every class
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

    // --- 1.1.2 merge along the view: strips k cells long pointing at the camera, fixed in the world
    {
        using lg::spike::LodLight;
        std::vector<LodLight> row;  // 40 lamps every 10 m along +x (the view direction), white, 1000 cd each
        for (int i = 0; i < 40; ++i) row.push_back({5.0f + 10.0f * i, 0, 5.0f, 1, 1, 1, 1000});
        auto sq = lg::spike::merge_lights(row, 160);
        auto k1 = lg::spike::merge_lights_aniso(row, 160, 1, 0.0f);
        CHECK(k1.size() == sq.size() && sq.size() == 3);  // k = 1: the same as square cells
        auto k4 = lg::spike::merge_lights_aniso(row, 160, 4, 0.0f);  // strips along x (angle 0): 640 m long
        CHECK(k4.size() == 1);
        double sum = 0;
        for (auto& l : k4) sum += l.cd;
        CHECK(std::fabs(sum - 40000) < 1);  // light is conserved
        auto across = lg::spike::merge_lights_aniso(row, 160, 4, 1.5707963f);  // strips along z: the row lies across them
        CHECK(across.size() == 3);  // nothing merged across the view beyond the square cells
        std::vector<LodLight> grid;  // 100 x 100 m grid, 10 m spacing
        for (int i = 0; i < 10; ++i)
            for (int j = 0; j < 10; ++j) grid.push_back({5.0f + 10 * i, 0, 5.0f + 10 * j, 1, 0.5f, 0.2f, 500});
        CHECK(lg::spike::merge_lights_aniso(grid, 20, 2, 0.3f).size() < lg::spike::merge_lights(grid, 20).size());
        auto m1 = lg::spike::merge_lights_aniso(grid, 20, 2, 0.3f), m2 = lg::spike::merge_lights_aniso(grid, 20, 2, 0.3f);
        bool same = m1.size() == m2.size();
        for (size_t i = 0; same && i < m1.size(); ++i) same = m1[i].x == m2[i].x && m1[i].z == m2[i].z && m1[i].cd == m2[i].cd;
        CHECK(same);  // deterministic
        // lamps merged are counted (also through a second merge), and written brighter by n^alpha
        CHECK(sq.size() == 3 && sq[0].n == 16 && k4[0].n == 40);
        auto twice = lg::spike::merge_lights(sq, 200);
        CHECK(twice.size() == 2 && twice[0].n + twice[1].n == 40);
        CHECK(lg::spike::merged_cd(row[0], 0.25f, 160) == 1000.0f);  // a single lamp: as it is
        CHECK(k4[0].cd == 1000.0f * k4[0].n);                        // merging conserves light
        // far cells (500 m+): the full sum, boosted by n^alpha; no boost without alpha
        CHECK(std::fabs(lg::spike::merged_cd(k4[0], 0.25f, 600) - k4[0].cd * std::pow((float)k4[0].n, 0.25f)) < 1);
        CHECK(lg::spike::merged_cd(k4[0], 0.0f, 600) == k4[0].cd);
        // near cells: three lamps a few metres apart are drawn as one lamp of 1.3x their average, not 3x
        std::vector<LodLight> tri = {{1, 0, 1, 1, 1, 1, 1000}, {6, 0, 2, 1, 1, 1, 1000}, {3, 0, 6, 1, 1, 1, 800}};
        auto t1 = lg::spike::merge_lights(tri, 14);
        CHECK(t1.size() == 1 && std::fabs(t1[0].cd - 2800.0f) < 1 && t1[0].n == 3);
        CHECK(std::fabs(lg::spike::merged_cd(t1[0], 0.25f, 14) - 2800.0f * 1.3f / 3) < 1);
        // no step with distance: the same lamps never get dimmer in a coarser cell, and over a city (lamps per
        // cell growing with its area) the light per area climbs at most 2.5x from one band to the next
        for (float rho : {5e-4f, 2e-4f}) {
            float prev = 0, prev_fixed = 0;
            for (float c : {88.0f, 200.0f, 320.0f, 700.0f, 1500.0f}) {
                const float n = std::max(1.0f, rho * c * c);
                LodLight m{0, 0, 0, 1, 1, 1, 1000 * n, 0, 0, (uint16_t)n}, f{0, 0, 0, 1, 1, 1, 20000, 0, 0, 20};
                const float area = lg::spike::merged_cd(m, 0.25f, c) / (c * c), fixed = lg::spike::merged_cd(f, 0.25f, c);
                CHECK(prev == 0 || (area <= prev * 2.5f && area >= prev * 0.6f));
                CHECK(fixed >= prev_fixed * 0.999f || c > 700);
                prev = area;
                prev_fixed = fixed;
            }
        }
    }
    // --- 1.1.2 packed lights (16 bytes): positions, colour, intensity and counts survive the round trip
    {
        std::vector<lg::spike::LodLight> ls = {{-12000.5f, 812.25f, 9000.0f, 1, 0.463f, 0.176f, 7500, 1, 3, 1},
                                               {35.2f, -40.0f, -11999, 0.62f, 0.07f, 1, 2.5e6f, 0, 1, 900}};
        auto p = lg::spike::pack_lights(ls);
        auto u = lg::spike::unpack_lights(p);
        CHECK(sizeof(lg::spike::PackedLight) == 16 && u.size() == 2);
        bool ok = true;
        for (size_t i = 0; i < 2; ++i)
            ok = ok && std::fabs(u[i].x - ls[i].x) < 0.3f && std::fabs(u[i].z - ls[i].z) < 0.3f && std::fabs(u[i].y - ls[i].y) < 0.13f &&
                 std::fabs(u[i].g - ls[i].g) < 0.003f && std::fabs(u[i].cd / ls[i].cd - 1) < 0.001f && u[i].n == ls[i].n && u[i].cls == ls[i].cls &&
                 u[i].far_only == ls[i].far_only;
        CHECK(ok);
    }
    // --- 1.1.2 late-night state in the file: no hidden copies, no night animation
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
        CHECK(ndyn == 2000 + dyn.dimmed);             // dynamic: dimmed lamps stored twice
        CHECK(nlate == 2000 - late.night_off);        // late: part-night lamps left out
        CHECK(eve.night_off == late.night_off && eve.dimmed == late.dimmed && late.dimmed > 600);
        CHECK(count(tmp + "t_eve.obj", "lumengrid/night") == 0 && count(tmp + "t_dyn.obj", "lumengrid/night") > 0);
        CHECK(count(tmp + "t_late.obj", " 4500cd ") > 600);  // dimmed lamps written at half intensity
    }

    std::printf(g_fail ? "spike_b: %d failures\n" : "spike_b: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
