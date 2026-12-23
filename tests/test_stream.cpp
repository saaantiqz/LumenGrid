// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Host tests: drawn and loading distance per altitude and setting, tiles read, date line and poles, the
// settings file (defaults, broken values, round trip).
#include "spike/stream_logic.h"
#include "spike/tile_cache.h"

#include <cmath>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <cstdlib>

using namespace lg::spike;

static int g_fail = 0;
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } \
    } while (0)

int main() {
    // --- distances: horizon mode
    for (double alt : {2.0, 300.0, 610.0, 1500.0, 3000.0, 6000.0, 10700.0, 13000.0}) {
        Radii r = radii_for(alt, 0);
        auto t = tiles_within(50.03, 8.57, r.load);  // EDDF
        std::printf("alt %6.0f m: draw %3.0f km, load %3.0f km, %3zu tiles at EDDF\n", alt, r.vis / 1000, r.load / 1000, t.size());
        CHECK(r.vis >= 50000 && r.vis <= kMaxVisM && r.load <= kMaxRadiusM && r.load - r.vis <= kLoadMarginM + 1);
    }
    CHECK(std::fabs(radii_for(2, 0).vis - 55200) < 500);     // on the ground: ~55 km
    CHECK(std::fabs(radii_for(610, 0).vis - 118200) < 1500); // 2,000 ft: horizon 88 km + 30
    CHECK(radii_for(10700, 0).vis == kMaxVisM);              // cruise: capped (1.1.1: 650 km)
    CHECK(radii_for(10700, 0).load == kMaxRadiusM);
    CHECK(tiles_within(50.03, 8.57, radii_for(10700, 0).load).size() < 80);  // 1.1.1 at FL350: ~200 tiles
    // --- distances: the user's setting is the drawn distance at any height, loading only 15 km further
    for (int km : {20, 50, 100, 200}) {
        Radii lo = radii_for(3000, km), hi = radii_for(12000, km);
        CHECK(std::fabs(hi.vis - km * 1000.0) < 1 && std::fabs(hi.load - (km * 1000.0 + kLoadMarginUserM)) < 1);
        CHECK(lo.vis <= km * 1000.0 + 1);
    }
    CHECK(radii_for(2, 200).vis == radii_for(2, 0).vis);  // a setting beyond the horizon changes nothing on the ground
    CHECK(radii_for(12000, 20).vis == 20000);  // 1.1.1 drew 50 km for 20-49 km settings
    CHECK(tiles_within(50.03, 8.57, radii_for(12000, 20).load).size() <= 4);
    // --- tiles: date line and poles
    {
        auto t = tiles_within(-17.7, 179.9, 60000);  // Fiji, on the date line
        bool east = false, west = false;
        for (auto& [la, lo] : t) { east |= lo == 179; west |= lo == -180; CHECK(lo >= -180 && lo <= 179); }
        CHECK(east && west);
        CHECK(tile_near_from(-17.7, 179.9, -18, -180) < 15000);
        CHECK(tile_near_from(-17.7, -179.95, -18, 179) < 15000);
        auto p = tiles_within(89.5, 10.0, 100000);  // near the north pole: whole ring, no row 90
        for (auto& [la, lo] : p) CHECK(la <= 89 && la >= 88);
        CHECK(p.size() > 100 && p.size() <= 720);
        auto s = tiles_within(-89.9, 0, 50000);
        for (auto& [la, lo] : s) CHECK(la >= -90);
        CHECK(!s.empty());
    }
    // --- settings: defaults, round trip, broken files
    {
        Settings d;
        CHECK(std::fabs(d.bright - 0.8f) < 1e-6 && std::fabs(d.opt.traffic - 0.7f) < 1e-6 && std::fabs(d.opt.houses - 0.7f) < 1e-6);
        CHECK(d.opt.extras == 1.0f && d.opt.motorway == -1 && d.opt.country == -1 && d.range_km == 0);
        Settings a;
        a.bright = 1.3f; a.range_km = 120; a.opt.traffic = 0.4f; a.opt.houses = 1.6f; a.opt.extras = 0; a.opt.motorway = 1; a.opt.country = 0; a.fade = true;
        Settings b;
        CHECK(settings_from_text(settings_to_text(a, "mine"), b));
        CHECK(std::fabs(b.bright - 1.3f) < 0.01f && b.range_km == 120 && std::fabs(b.opt.traffic - 0.4f) < 0.01f && b.opt.extras == 0);
        CHECK(b.opt.motorway == 1 && b.opt.country == 0 && b.fade);
        Settings c;
        CHECK(settings_from_text("brightness nan\ntraffic inf\nhouses -inf\nrange_km 1e30\nextras 0.5\n", c));
        CHECK(std::isfinite(c.bright) && c.bright == d.bright && c.opt.traffic == d.opt.traffic && c.opt.houses == d.opt.houses);
        CHECK(c.range_km == 0 && c.opt.extras == 0.5f);
        Settings e;
        CHECK(!settings_from_text("", e) && !settings_from_text("\x01\x02garbage\n\n", e) && !settings_from_text("hello world\n", e));
        CHECK(e.bright == d.bright);  // untouched
        Settings f;
        settings_from_text("range_km 5\n", f);   CHECK(f.range_km == kRangeMinKm);
        settings_from_text("range_km 650\n", f); CHECK(f.range_km == 0);   // 1.1.1 allowed 400: now "horizon"
        settings_from_text("range_km 300\n", f); CHECK(f.range_km == 0);
        settings_from_text("range_km 299\n", f); CHECK(f.range_km == 299);
        settings_from_text("brightness 9\ntraffic -3\nmotorway 7\n", f);
        CHECK(f.bright == 2.0f && f.opt.traffic == 0.0f && f.opt.motorway == 1);
        Settings g;  // Windows line ends, a truncated last line
        CHECK(settings_from_text("LumenGrid preset: x\r\nbrightness 0.5\r\nhouses 1.2\r\ntraff", g) && g.bright == 0.5f && std::fabs(g.opt.houses - 1.2f) < 1e-6);
    }
    // --- 1.2 settings: new lines round trip; per-computer lines only in the prefs file; old files keep defaults
    {
        Settings a;
        a.color = -0.6f; a.alt_dim = 0.4f; a.late_night = false; a.fps_target = 45; a.off_near = "EGLL KJFK:8";
        Settings b;
        CHECK(settings_from_text(settings_to_text(a, "x", true), b));
        CHECK(std::fabs(b.color + 0.6f) < 0.01f && std::fabs(b.alt_dim - 0.4f) < 0.01f && !b.late_night && b.fps_target == 45 && b.off_near == "EGLL KJFK:8");
        Settings c;
        settings_from_text(settings_to_text(a, "preset"), c);  // a preset: no per-computer lines
        CHECK(c.fps_target == 0 && c.off_near.empty() && !c.late_night);
        Settings mine;
        mine.fps_target = 30; mine.off_near = "LFPG";
        Settings k = keep_machine(a, mine);
        CHECK(k.fps_target == 30 && k.off_near == "LFPG" && k.color == a.color);
        Settings d, old11;
        CHECK(settings_from_text("brightness 1.0\nrange_km 0\n", old11));  // a 1.1.1 file
        CHECK(old11.color == 0 && old11.alt_dim == 0 && old11.late_night && old11.fps_target == 0 && old11.off_near.empty());
        Settings e;
        settings_from_text("lamp_color 5\nhigh_alt_dim 3\nfps_target 7\noff_near -\r\n", e);
        CHECK(e.color == 1.0f && e.alt_dim == 0.7f && e.fps_target == 0 && e.off_near.empty());
        settings_from_text("fps_target 500\nlamp_color nan\n", e);
        CHECK(e.fps_target == 120 && e.color == 1.0f);
    }
    // --- airports list
    {
        auto v = parse_off_near(" egll, kjfk:8;LFPG:0.2  x  TOOLONGNAME EGLL lowi:999 KSEA:abc\r\n");
        CHECK(v.size() == 5);
        CHECK(v[0].icao == "EGLL" && v[0].km == kOffNearKm && v[1].icao == "KJFK" && v[1].km == 8 && v[2].km == 1.0f && v[3].km == 50.0f);
        CHECK(v[4].icao == "KSEA" && v[4].km == kOffNearKm);
        CHECK(off_near_text(v) == "EGLL KJFK:8 LFPG:1 LOWI:50 KSEA");
        CHECK(parse_off_near("").empty() && parse_off_near("-").empty() && parse_off_near("A$B").empty());
    }
    // --- lamp colour
    {
        float o[3] = {1.0f, 0.463f, 0.176f}, w[3] = {1.0f, 0.463f, 0.176f}, n[3] = {1.0f, 0.705f, 0.42f};
        shift_color(o, -1);  CHECK(std::fabs(o[1] - 0.463f) < 1e-3f);           // already sodium
        shift_color(w, 1);   CHECK(std::fabs(w[1] - 0.82f) < 1e-3f && std::fabs(w[2] - 0.64f) < 1e-3f);  // 4000 K
        shift_color(n, 0);   CHECK(n[1] == 0.705f);                              // auto: unchanged
        shift_color(n, -0.5f); CHECK(n[1] < 0.705f && n[1] > 0.463f && n[0] == 1.0f);
    }
    // --- high-altitude dimming: levels with hysteresis
    {
        CHECK(alt_dim_level(500, 0) == 0 && alt_dim_level(2300, 0) == 1 && alt_dim_level(2100, 0) == 0);
        CHECK(alt_dim_level(1900, 1) == 1 && alt_dim_level(1700, 1) == 0);  // no flip-flop at the boundary
        CHECK(alt_dim_level(11000, 0) == 3 && alt_dim_level(100, 3) == 0 && alt_dim_level(NAN, 2) == 2);
        auto lv = [](double alt, double ground, int cur) { return alt_dim_level(alt_dim_height(alt, ground), cur); };
        CHECK(lv(4066, 4061, 0) == 0 && lv(4066, 4061, 3) == 0);                  // parked at La Paz: never dimmed
        CHECK(lv(5300, 4061, 0) == 1 && lv(8000, 4061, 1) == 3);                  // climbing out: step by step
        for (double a : {500.0, 2300.0, 4800.0, 7300.0, 11000.0})                 // low ground: as before
            CHECK(lv(a, 0, 0) == alt_dim_level(a, 0) && lv(a, 30, 0) == alt_dim_level(a, 0) && lv(a, NAN, 0) == alt_dim_level(a, 0));
        for (double g = 0; g <= 4800; g += 100) CHECK(lv(11000, g, 3) == 3);      // cruise over the Alps: steady
        CHECK(lv(400, 450, 0) == 0 && std::isnan(alt_dim_height(NAN, NAN)));      // camera below the aircraft's ground
        CHECK(alt_dim_factor(0, 0.6f) == 1.0f && std::fabs(alt_dim_factor(3, 0.6f) - 0.4f) < 1e-6f && alt_dim_factor(3, 0) == 1.0f);
    }
    // --- FPS guard
    {
        FpsGuard g;
        CHECK(!g.update(0, 20, 1, 300) && g.limit_km == 0);  // off
        for (int i = 0; i < 2; ++i) g.update(40, 30, 1, 300);
        CHECK(g.limit_km == 0);                               // 2 s under: nothing yet
        CHECK(g.update(40, 30, 1, 300) && g.limit_km == 240); // 3 s: 20 % less
        for (int i = 0; i < 60; ++i) g.update(40, 10, 1, g.limit_km);
        CHECK(g.limit_km == kGuardMinKm);                     // never below the minimum
        g.update(40, 41, 1, 40);  CHECK(g.low_s == 0 && g.high_s == 0);  // in the band: hold
        for (int i = 0; i < 15; ++i) g.update(40, 60, 1, 40);
        CHECK(g.limit_km == 46);                              // 15 s well above: 15 % further
        for (int i = 0; i < 400; ++i) g.update(40, 60, 1, g.limit_km);
        CHECK(g.limit_km == 0);                               // grows back to no limit
        g.update(40, 30, 1, 300); g.update(40, NAN, 1, 300); g.update(40, 30, 1, 300); g.update(40, 30, 1, 300);
        CHECK(g.limit_km == 0);                               // a bad sample restarts the count
        g.limit_km = 100;
        CHECK(g.update(0, 30, 1, 100) && g.limit_km == 0);    // switched off: limit gone
        // A frame cap at the target (30 on 30, 60 on 60): "well above" never comes, yet a dip must not shorten the
        // distance for good.
        for (int cap : {30, 60}) {
            FpsGuard k;
            for (int i = 0; i < 24; ++i) k.update(cap, cap * 0.7, 1, k.limit_km > 0 ? k.limit_km : 300);
            CHECK(k.limit_km < 80);
            int s = 0;
            while (k.limit_km > 0 && s < 3600) { k.update(cap, s % 20 == 0 ? cap - 2 : cap, 1, k.limit_km); ++s; }  // a slow second now and then
            CHECK(k.limit_km == 0 && s > 60 && s < 1200);
        }
        {   // The PC really cannot do more than 100 km: it settles there, never drifts down, and tries ever less often.
            FpsGuard k;
            k.limit_km = 100;
            int ups = 0, late = 0;
            double lo = 1e9, hi = 0;
            for (int i = 0; i < 7200; ++i) {
                const double was = k.limit_km;
                k.update(30, k.limit_km > 100 ? 25 : 30, 1, k.limit_km);
                if (k.limit_km > was) { ++ups; if (i >= 3600) ++late; }
                lo = std::min(lo, k.limit_km);
                hi = std::max(hi, k.limit_km);
            }
            CHECK(lo == 100 && hi == std::floor(100 * 1.15) && ups <= 16 && late <= 7);
        }
        CHECK(guarded_range_km(0, 0) == 0 && guarded_range_km(0, 120) == 120 && guarded_range_km(80, 120) == 80 && guarded_range_km(200, 120) == 120);
    }
    // --- the list of pieces: what is in it stays where it is while it grows, and a piece's number only goes up
    {
        struct P { uint32_t gen = 0; bool alive = false; int v = 0; std::string s; };
        BlockList<P> l;
        CHECK(l.empty() && !(l.begin() != l.end()));
        std::vector<P*> at;
        for (int i = 0; i < 100000; ++i) {
            P& p = l.emplace_back();
            CHECK(&p == &l.back());
            p.v = i;
            at.push_back(&p);
        }
        bool ok = l.size() == 100000;
        for (int i = 0; i < 100000; ++i) ok = ok && &l[i] == at[i] && l[i].v == i;
        long long sum = 0;
        for (auto& p : l) sum += p.v;
        CHECK(ok && sum == 100000LL * 99999 / 2);
        P& p = l[777];
        uint32_t last = p.gen;
        for (int life = 0; life < 50; ++life) {
            p.alive = true; p.v = 5; p.s = "x";
            renew_piece(p);
            CHECK(p.gen > last && !p.alive && p.v == 0 && p.s.empty());
            last = p.gen;
        }
    }
    // --- bug report: only our own lines leave Log.txt, never another program's (seen in a real log: a line of
    // another add-on left unfinished, with an email field, and ours following on it)
    {
        const std::string log =
            "Log.txt for X-Plane 12.4.4\r\nCPU type: X\r\n\r\nFetching plugins for C:\\Users\\Sam/X-Plane 12/Resources/plugins\n"
            "Loaded: C:\\Users\\Sam/X-Plane 12/Resources/plugins/Other/win.xpl (other).\n"
            "Loaded: C:\\Users\\Sam/X-Plane 12/Resources/plugins/LumenGrid/win_x64/LumenGrid.xpl (claude.lumengrid).\n"
            "Other 15:13 Request email=sam@example.com&pcid=SECRET1LumenGrid: stream: hello\n"
            "LumenGrid: stream: cache in c:/users/sam/X-Plane 12/x, c:/users/samuel/y\n"
            "0:08:46.565 E/OBJ: Resources/plugins/LumenGrid/generated/a.obj failed\n"
            "0:08:46.565 LiveTraffic: token=SECRET2 next to LumenGrid\nOther: SECRET3 about LumenGrid\nOther: SECRET4\n";
        std::vector<std::string> head, ours;
        bug_report_lines(log, head, ours);
        CHECK(head.size() == 3 && head[1] == "CPU type: X");
        CHECK(ours.size() == 4 && ours[1] == "LumenGrid: stream: hello");
        std::string r;
        for (auto* v : {&head, &ours}) for (auto& l : *v) r += l + "\n";
        CHECK(r.find("SECRET") == std::string::npos && r.find("email") == std::string::npos);
        hide_folder(r, "C:\\Users\\Sam\\", "<home>");
        CHECK(r.find("Loaded: <home>/X-Plane 12/") != std::string::npos && r.find("cache in <home>/X-Plane 12/x, c:/users/samuel/y") != std::string::npos);
        std::string t = "off near EGLL, a.b+c@mail.example.org! x @ y, @me, me@pc";
        hide_emails(t);
        CHECK(t == "off near EGLL, <email>! x @ y, @me, me@pc");
        hide_folder(t, "/", "?");
        CHECK(t[0] == 'o');  // a root folder is never replaced
        std::vector<std::string> h2, o2;
        std::string many;
        for (int i = 0; i < 80; ++i) many += "line\n";
        bug_report_lines(many, h2, o2);
        CHECK(h2.size() == 60 && o2.empty());
    }
    // --- 1.2 quality: merge strips along the view
    {
        CHECK(quality_spec(3).px == 0 && quality_spec(2).px == 0 && quality_spec(0).px > quality_spec(1).px && quality_spec(1).px > 0);
        CHECK(quality_spec(2).hscale == 1 && quality_spec(3).hscale < 1 && quality_spec(0).hscale > 1);
        CHECK(quality_spec(9).px == quality_spec(3).px && quality_spec(-1).px == quality_spec(0).px);
        const double db = 1.5 * 60 * 0.017453292519943295 / 1920;  // 1.5 px at 60 deg over 1920 px (Medium-ish)
        CHECK(radial_ratio(db, 80000, 2000, 320) > 6 && radial_ratio(db, 80000, 2000, 320) < 7);  // LA far field: ~6.5 cells (curvature: +500 m)
        CHECK(radial_ratio(db, 10000, 2000, 80) < 1);  // near: square cells
        CHECK(radial_ratio(db, 5000, -50, 50) == 0);   // camera below the ground there: nothing
        CHECK(radial_ratio(db, 300000, 10700, 1500) < radial_ratio(db, 300000, 0.0 + 10700 - 7000, 1500));  // curvature counted
        CHECK(radial_k(0.5, 0, 8) == 1 && radial_k(2.2, 1, 8) == 1 && radial_k(2.6, 1, 8) == 2 && radial_k(9, 1, 8) == 8 && radial_k(40, 1, 8) == 8);
        CHECK(radial_k(4.5, 2, 8) == 2 && radial_k(5.2, 2, 8) == 4);  // up only well past the step
        CHECK(radial_k(3.4, 4, 8) == 4 && radial_k(3.0, 4, 8) == 2);  // down only below 0.8 x
        CHECK(radial_k(40, 1, 1) == 1);                               // Ultra: never
        const double st = 6.283185307179586 / kRadialSectors;
        CHECK(radial_sector(0.01, -1) == 0 && radial_sector(-0.01, -1) == kRadialSectors - 1 && radial_sector(6.3, -1) == 0);
        CHECK(radial_sector(st * 1.1, 0) == 0 && radial_sector(st * 1.2, 0) == 1);  // hysteresis: 1.25 half-steps
        CHECK(std::fabs(sector_angle(0) - st / 2) < 1e-12);
        Settings s;
        CHECK(s.quality == 2);
        s.quality = 0;
        Settings r;
        CHECK(settings_from_text(settings_to_text(s, "q"), r) && r.quality == 0);
        CHECK(settings_from_text("quality 7\n", r) && r.quality == 3);
        CHECK(std::string(quality_name(1)) == "Medium");
    }
    {  // Disk cache of placed lamps: round trip, keys, changed source files, cut-off files, trimming.
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / "lumengrid_cache_test";
        fs::remove_all(dir);
        fs::create_directories(dir);
        const std::string d = dir.u8string() + "/", dep = d + "roads.net", path = d + cache_file_name(50, 8, "key A");
        { FILE* f = std::fopen(dep.c_str(), "wb"); std::fputs("road", f); std::fclose(f); }
        std::vector<lg::lamps::RoadLamp> ls;
        std::vector<float> gr;
        for (int i = 0; i < 1000; ++i) {
            ls.push_back({50 + i * 0.000731, 8 + i * 0.000977, 8.5f + (i % 3), (uint8_t)(i % 8), (uint8_t)(i % 4), (uint8_t)(i % 4), (uint8_t)(i & 1),
                          (uint8_t)(i % 4), (uint8_t)(i * 7), (uint8_t)(i % 13), (uint8_t)(i * 3), (uint8_t)(i * 5)});
            gr.push_back(100.25f + i);
        }
        CHECK(cache_file_name(50, 8, "key A") != cache_file_name(50, 8, "key B") && cache_file_name(50, 8, "k").rfind("+50+008_", 0) == 0);
        CHECK(cache_save(path, "key A", 50, 8, ls, gr, 123.5, {dep}));
        CachedTile t;
        std::string why;
        CHECK(cache_load(path, "key A", 50, 8, t, &why) && t.lamps.size() == 1000 && t.ground.size() == 1000 && t.road_km == 123.5);
        double worst = 0;
        bool same = true;
        for (int i = 0; i < 1000; ++i) {
            worst = std::max({worst, std::fabs(t.lamps[i].lat - ls[i].lat), std::fabs(t.lamps[i].lon - ls[i].lon)});
            same = same && t.ground[i] == gr[i] && t.lamps[i].head_m == ls[i].head_m && t.lamps[i].kind == ls[i].kind && t.lamps[i].color == ls[i].color &&
                   t.lamps[i].level == ls[i].level && t.lamps[i].far_only == ls[i].far_only && t.lamps[i].road == ls[i].road &&
                   t.lamps[i].dir == ls[i].dir && t.lamps[i].step == ls[i].step && t.lamps[i].gap == ls[i].gap && t.lamps[i].block == ls[i].block;
        }
        CHECK(same && worst < 1e-7);  // ~1 cm
        CHECK(!cache_load(path, "key B", 50, 8, t, &why) && why == "other settings or scenery");
        CHECK(!cache_load(d + "none.lgc", "key A", 50, 8, t, &why) && why == "no file");
        { FILE* f = std::fopen(dep.c_str(), "ab"); std::fputs(" changed", f); std::fclose(f); }
        CHECK(!cache_load(path, "key A", 50, 8, t, &why) && why == "a scenery file changed");
        CHECK(cache_save(path, "key A", 50, 8, ls, gr, 1, {dep}) && cache_load(path, "key A", 50, 8, t));
        fs::resize_file(fs::u8path(path), fs::file_size(fs::u8path(path)) - 10);
        CHECK(!cache_load(path, "key A", 50, 8, t, &why) && why == "cut off");
        CHECK(cache_save(path, "key A", 50, 8, {}, {}, 0, {}) && cache_load(path, "key A", 50, 8, t) && t.lamps.empty());  // sea tile
        CHECK(!cache_save(path, "key A", 50, 8, ls, {}, 0, {}));  // heights missing: refused
        // Trim: oldest files go first, down to 80 % of the limit; fresh files stay.
        for (int i = 0; i < 6; ++i) CHECK(cache_save(d + cache_file_name(i, 0, "k"), "k", i, 0, ls, gr, 0, {}));
        const uint64_t one = fs::file_size(fs::u8path(d + cache_file_name(0, 0, "k")));
        for (int i = 0; i < 6; ++i)
            fs::last_write_time(fs::u8path(d + cache_file_name(i, 0, "k")), fs::file_time_type::clock::now() - std::chrono::hours(10 - i));
        { FILE* f = std::fopen((d + "x.lgc.tmp").c_str(), "wb"); std::fclose(f); }
        size_t removed = 0;
        const uint64_t left = cache_trim(d, one * 5, &removed);  // 6 files + the small sea tile: down to 4 files' worth
        CHECK(removed == 3 && left <= one * 4 && !fs::exists(fs::u8path(d + cache_file_name(2, 0, "k"))) && fs::exists(fs::u8path(d + cache_file_name(5, 0, "k"))));
        CHECK(!fs::exists(fs::u8path(d + "x.lgc.tmp")));
        CHECK(cache_trim(d, one * 100, &removed) == left && removed == 0);
        fs::remove_all(dir);
    }
    // --- daylight: every piece is taken down within a few frames, however many are down already. The rules of
    // walk() and apply(): each tile first decides what its pieces show, then makes the changes, 48 a frame in all.
    for (int down : {0, 20, 60, 200, 5000}) {
        std::vector<int> cur(down, -1);
        cur.resize(down + 800, 5);  // 800 pieces show detail level 5, and all 800 + down want it
        int frames = 0;
        for (; frames < 100 && std::count(cur.begin(), cur.end(), 5) > 0; ++frames) {
            int budget = 48;
            for (size_t t0 = 0; t0 < cur.size(); t0 += 100) {
                const size_t t1 = std::min(t0 + 100, cur.size());
                for (size_t i = t0; i < t1; ++i)
                    if (costs_change(5, cur[i], true) && budget > 0) --budget;
                for (size_t i = t0; i < t1; ++i)
                    if (cur[i] >= 0 && budget > 0) { --budget; cur[i] = -1; }
            }
        }
        CHECK(frames == 17);  // 800 / 48
    }
    CHECK(costs_change(5, -1, false) && costs_change(5, 4, false) && !costs_change(5, 5, false) && !costs_change(-1, 5, false));
    // --- light files: what a piece past the drawn distance has prepared stays loaded (it was dropped and loaded
    // again for ever, ~1,500 files per 10 s in a 1.2 flight), and nothing it does not need does.
    for (int prep = 0; prep < 10; ++prep)
        for (int b = 0; b < 10; ++b) {
            CHECK(keep_band(b, -1, prep, true, false) == (std::abs(b - prep) <= 1));
            CHECK(keep_band(b, prep, -1, true, false) == (std::abs(b - prep) <= 1));
            CHECK(keep_band(b, prep, 0, true, false) == (std::abs(b - prep) <= 1));  // in view again: an old prep counts for nothing
            CHECK(!keep_band(b, -1, prep, false, false) && !keep_band(b, prep, prep, false, false) && !keep_band(b, -1, -1, true, true));
            CHECK(keep_band(b, prep, -1, false, true) == (b == prep));  // a tile's own object
        }
    std::printf(g_fail ? "stream: %d failures\n" : "stream: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
