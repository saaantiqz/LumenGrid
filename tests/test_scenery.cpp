// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Unit tests: DSF network reader (synthetic file), .net lamp-rule parser, lamp placer, noise equalisation.
#include "lamps/placer.h"
#include "scenery/dsf.h"
#include "scenery/netdef.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } \
    } while (0)

using namespace lg;

struct Buf {
    std::vector<uint8_t> b;
    void u8(uint8_t v) { b.push_back(v); }
    void u16(uint16_t v) { u8(v & 255); u8(v >> 8); }
    void u32(uint32_t v) { u16(v & 0xffff); u16(v >> 16); }
    void f32(float f) { uint32_t v; std::memcpy(&v, &f, 4); u32(v); }
    void str(const char* s) { while (*s) u8((uint8_t)*s++); u8(0); }
    void raw(const Buf& o) { b.insert(b.end(), o.b.begin(), o.b.end()); }
};
static Buf atom(const char* id, const Buf& body) {
    Buf a;
    a.u8(id[3]); a.u8(id[2]); a.u8(id[1]); a.u8(id[0]);  // stored little-endian
    a.u32((uint32_t)body.b.size() + 8);
    a.raw(body);
    return a;
}

static const char* kNet =
    "A\n800\nROADS\n"
    "VROAD test\nROAD_DRAPED 0 7 0.1 0\nROAD_DRAPE_CHOICE 0.0 701\nROAD_DRAPE_CHOICE 10.0 703\n"
    "ROAD_TYPE 701 18.0 32.0 0 1 1 1\nROAD_CENTER 9.0\n"
    "SEGMENT_DRAPED 5 0 8000 1 1.7 298 16.2 414 asphalt\n"
    "OBJECT_DRAPED DIST lib/g10/streetlights/ResLt1V1.obj 4.0 4.0 90 90 40 40 15/12 15/12 2 2\n"
    "OBJECT_FREQ 0 1 512 0.5 256 0.25 128 0.25 0 0\n"
    "OBJECT_ALT lib/g10/streetlights/ResShort.obj\n"
    "OBJECT_DRAPED DIST network/structures/Pier.obj 9 9 0 0 64 64 32 32 2 2\n"
    "OBJECT_FREQ 0 1 512 0.5 256 0.25 128 0.25 0 0\n"
    "ROAD_TYPE 703 18.0 32.0 0 1 1 1\n"
    "OBJECT_GRADED DIST lib/g10/streetlights/HwyLt2BarMnt.obj 14 14 -90 -90 50 50 10 10 2 2\n";

static int global_dsf(const char* path) {
    scen::DsfNet net;
    std::string err;
    bool ok = scen::read_dsf_file(path, net, err);
    std::printf("global dsf: %s, %zu road chains, %zu points, %zu net defs %s\n", ok ? "read" : "FAILED", net.chains.size(), net.pts.size(), net.net_defs.size(), err.c_str());
    CHECK(ok && !net.overlay && net.chains.size() > 1000);
    scen::DsfNet head;
    CHECK(scen::read_dsf_header_file(path, head, err) && head.compressed && !head.overlay);
    scen::ElevGrid g;
    CHECK(scen::read_dsf_elevation_file(path, 34, -118, 64, g, err) && g.ok());
    if (g.ok()) {
        float basin = g.at(34.05, -118.25), desert = g.at(34.6, -117.8);  // downtown LA vs Mojave
        std::printf("global dsf: %zu terrain points, downtown %.0f m, high desert %.0f m\n", g.samples, basin, desert);
        CHECK(basin > 20 && basin < 250 && desert > 600 && desert < 1200);
    }
    std::printf(g_fail ? "scenery_global_dsf: %d failures\n" : "scenery_global_dsf: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}

int main(int argc, char** argv) {
    if (argc > 1) return global_dsf(argv[1]);
    // --- .net parser
    scen::NetDef net;
    CHECK(scen::parse_net(kNet, net));
    CHECK(net.lamp_rules == 2);
    const scen::RoadType* rt = net.resolve(7);
    CHECK(rt && rt->lamps.size() == 1);
    if (rt && rt->lamps.size() == 1) {
        const auto& r = rt->lamps[0];
        CHECK(std::fabs(r.lateral - (-5.0f)) < 1e-6);  // 4 m from the left edge of an 18 m road centred at 9
        CHECK(r.off_start == 15 && r.off_end == 12 && r.dist_min == 40 && r.freq_hi == 1.0f && r.prd[0] == 512);
        CHECK(r.kind == scen::LAMP_RESIDENTIAL);
    }
    CHECK(net.resolve(703) && net.resolve(703)->lamps[0].kind == scen::LAMP_HIGHWAY);
    CHECK(net.resolve(999) == nullptr);
    {   // CAR lanes mark a real road (rails and power lines have none)
        scen::NetDef n2;
        CHECK(scen::parse_net("A\n800\nROADS\nROAD_TYPE 5 10 10 0 1 1 1\nCAR_DRAPED 1 2.0 13 0 0 0\nROAD_TYPE 6 4 4 0 1 1 1\n", n2));
        CHECK(n2.resolve(5) && n2.resolve(5)->cars && n2.resolve(6) && !n2.resolve(6)->cars);
    }

    // --- synthetic DSF: one overlay chain of 3 points, 1 km east-west at 34N
    Buf prop; prop.str("sim/overlay"); prop.str("1"); prop.str("sim/exclude_net"); prop.str("-119/33/-118/34");
    Buf head = atom("HEAD", atom("PROP", prop));
    Buf netw; netw.str("test.net");
    Buf defn = atom("DEFN", atom("NETW", netw));
    const double lons[3] = {-118.5, -118.4945, -118.4891}, lat = 33.95;
    Buf pool; pool.u32(3); pool.u8(4);
    auto plane = [&](auto fn) { pool.u8(0); for (int i = 0; i < 3; ++i) pool.u32(fn(i)); };
    plane([&](int i) { return (uint32_t)std::llround((lons[i] + 119.0) * 4294967295.0); });
    plane([&](int) { return (uint32_t)std::llround((lat - 33.0) * 4294967295.0); });
    plane([&](int) { return 0u; });
    plane([&](int i) { return i == 1 ? 0u : (uint32_t)(i + 1); });
    Buf scal; for (float f : {1.0f, -119.0f, 1.0f, 33.0f, 65535.0f, -32768.0f, 0.0f, 0.0f}) scal.f32(f);
    Buf geod_body; geod_body.raw(atom("PO32", pool)); geod_body.raw(atom("SC32", scal));
    Buf geod = atom("GEOD", geod_body);
    Buf cmds; cmds.u8(1); cmds.u16(0); cmds.u8(3); cmds.u8(0); cmds.u8(6); cmds.u8(7); cmds.u8(10); cmds.u16(0); cmds.u16(3);
    cmds.u8(32); cmds.u8(2); cmds.u8('h'); cmds.u8('i');  // comment
    Buf file; for (const char* c = "XPLNEDSF"; *c; ++c) file.u8((uint8_t)*c);
    file.u32(1); file.raw(head); file.raw(defn); file.raw(geod); file.raw(atom("CMDS", cmds));
    for (int i = 0; i < 16; ++i) file.u8(0);

    scen::TileNetworks tn;
    std::string err;
    CHECK(scen::read_dsf_mem(file.b.data(), file.b.size(), tn.dsf, err));
    CHECK(err.empty());
    CHECK(tn.dsf.overlay && tn.dsf.exclude_net.size() == 1 && tn.dsf.exclude_net[0].west == -119);
    CHECK(tn.dsf.net_defs.size() == 1 && tn.dsf.net_defs[0] == "test.net");
    CHECK(tn.dsf.chains.size() == 1 && tn.dsf.chains[0].count == 3 && tn.dsf.chains[0].subtype == 7);
    CHECK(tn.dsf.chains_ending_on_junction == 1);
    if (!tn.dsf.pts.empty()) CHECK(std::fabs(tn.dsf.pts[2].lon - lons[2]) < 1e-6 && std::fabs(tn.dsf.pts[0].lat - lat) < 1e-6);
    // Corrupt stream must fail cleanly, never crash.
    {
        std::vector<uint8_t> bad = file.b;
        bad.resize(bad.size() - 30);
        scen::DsfNet d;
        std::string e2;
        scen::read_dsf_mem(bad.data(), bad.size(), d, e2);  // result may be partial; must not crash
        uint8_t junk[40] = {'X', 'P', 'L', 'N', 'E', 'D', 'S', 'F', 1, 0, 0, 0, 0xff, 0xff, 0xff, 0x7f};
        CHECK(!scen::read_dsf_mem(junk, 16, d, e2));
    }

    // --- placement: 1 km road, 40 m spacing, 15 m / 12 m end offsets, FREQ band 0..1 -> every slot
    tn.defs.push_back(std::make_shared<scen::NetDef>(net));
    std::vector<lamps::RoadLamp> out;
    lamps::PlaceStats st;
    lamps::place_lamps(tn, [](double, double) { return true; }, out, st);
    CHECK(st.chains_with_rules == 1);
    CHECK(std::fabs(st.road_km - 1.0) < 0.02);
    CHECK(out.size() >= 24 && out.size() <= 25);  // floor((1000-15-12)/40)+1 = 25
    if (!out.empty()) {
        // Travelling east, lateral -5 m (left) puts lamps 5 m north of the road.
        CHECK(std::fabs((out[0].lat - lat) * 110574.0 - 5.0) < 0.2);
        CHECK(out[0].head_m > 5 && out[0].kind == scen::LAMP_RESIDENTIAL);
        for (const auto& l : out) CHECK(l.kind < lamps::kKindHeadlights && !l.far_only);  // side street: no traffic
    }
    // --- highway: far-only traffic streams, headlights on one side and tail lights on the other
    {
        scen::TileNetworks th = tn;
        th.dsf.chains[0].subtype = 703;
        std::vector<lamps::RoadLamp> o2;
        lamps::PlaceStats s2;
        lamps::place_lamps(th, [](double, double) { return true; }, o2, s2);
        size_t nh = 0, tail = 0, lot = 0;
        double north_h = 0, north_t = 0;
        for (const auto& l : o2) {
            if (l.kind == lamps::kKindHeadlights) { ++nh; north_h += (l.lat - lat) * 110574.0; CHECK(l.far_only && l.color == 4 && l.head_m < 2); }
            if (l.kind == lamps::kKindTaillights) { ++tail; north_t += (l.lat - lat) * 110574.0; CHECK(l.far_only && l.color == 5); }
            if (l.kind == lamps::kKindLot) ++lot;
        }
        CHECK(nh >= 5 && nh <= 40 && tail >= 5 && tail <= 40);  // 1 km at 25-75 m gaps, some skipped
        CHECK(lot == 0);                                             // no car parks on a highway
        if (nh && tail) CHECK(north_h / nh < -3 && north_t / tail > 3);  // east-bound: right side is south
    }

    // --- light options: the same lone 1 km road moved to Europe is a road between towns -> dark by default,
    // lit when asked; a European motorway keeps its traffic but loses its lamps; traffic can be switched off.
    {
        CHECK(lamps::rural_roads_dark(48.1, 11.6) && !lamps::rural_roads_dark(34.0, -118.2) && !lamps::rural_roads_dark(35.7, 139.7));
        scen::TileNetworks te = tn;
        for (auto& q : te.dsf.pts) { q.lat += 15.0; q.lon += 130.0; }  // ~48 N, 11 E (Bavaria)
        auto count = [](const std::vector<lamps::RoadLamp>& v, bool street) {
            size_t n = 0;
            for (const auto& l : v) n += (l.kind < lamps::kKindHeadlights) == street;
            return n;
        };
        std::vector<lamps::RoadLamp> o3;
        lamps::PlaceStats s3;
        lamps::place_lamps(te, [](double, double) { return true; }, o3, s3);
        CHECK(count(o3, true) == 0);
        lamps::PlaceOptions lit;
        lit.country = 1;
        o3.clear();
        lamps::place_lamps(te, [](double, double) { return true; }, o3, s3, nullptr, lit);
        CHECK(count(o3, true) >= 15);  // the road is ~0.75 km at 48 N (same degrees of longitude)
        lamps::PlaceOptions dark;
        dark.country = 0;
        o3.clear();
        lamps::place_lamps(tn, [](double, double) { return true; }, o3, s3, nullptr, dark);  // US road forced dark
        CHECK(count(o3, true) == 0);
        te.dsf.chains[0].subtype = 703;
        o3.clear();
        lamps::place_lamps(te, [](double, double) { return true; }, o3, s3);
        CHECK(count(o3, true) == 0 && count(o3, false) >= 10);  // autobahn: no lamps, traffic stays
        lamps::PlaceOptions notraffic;
        notraffic.traffic = false;
        o3.clear();
        lamps::place_lamps(te, [](double, double) { return true; }, o3, s3, nullptr, notraffic);
        CHECK(count(o3, false) == 0);
        // amounts: double traffic gives clearly more cars than normal
        o3.clear();
        lamps::place_lamps(te, [](double, double) { return true; }, o3, s3);
        size_t normal = count(o3, false);
        lamps::PlaceOptions busy;
        busy.traffic = 2.0f;
        o3.clear();
        lamps::place_lamps(te, [](double, double) { return true; }, o3, s3, nullptr, busy);
        CHECK(count(o3, false) > normal * 3 / 2);
    }

    // --- noise equalisation: band [0.2, 0.3) chosen ~10 % of the time
    {
        float prd[4] = {512, 256, 128, 0}, amp[4] = {0.5f, 0.25f, 0.25f, 0};
        int hit = 0, n = 40000;
        for (int i = 0; i < n; ++i) {
            float v = lamps::freq_noise(37.0 * i, 91.0 * i + 13.0, prd, amp);
            CHECK(v >= 0 && v <= 1);
            if (v >= 0.2f && v < 0.3f) ++hit;
        }
        CHECK(std::fabs(hit / double(n) - 0.10) < 0.03);
    }

    // --- terrain elevation from a synthetic base-mesh DSF (16-bit POOL + SCAL, 5 planes)
    {
        Buf pool;
        const uint16_t lon[3] = {16384, 49151, 16384}, lat[3] = {16384, 49151, 49151}, el[3] = {100, 300, 0};
        pool.u32(3); pool.u8(5);
        const uint16_t* planes[5] = {lon, lat, el, el, el};
        for (int p = 0; p < 5; ++p) { pool.u8(0); for (int i = 0; i < 3; ++i) pool.u16(planes[p][i]); }
        Buf scal;
        float sc[10] = {1, -118, 1, 33, 65535, 0, 0, 0, 0, 0};
        for (float f : sc) scal.f32(f);
        Buf geod;
        geod.raw(atom("POOL", pool));
        geod.raw(atom("SCAL", scal));
        Buf file;
        for (char c : std::string("XPLNEDSF")) file.u8((uint8_t)c);
        file.u32(1);
        file.raw(atom("GEOD", geod));
        for (int i = 0; i < 16; ++i) file.u8(0);
        scen::ElevGrid g;
        std::string err;
        CHECK(scen::read_dsf_elevation_mem(file.b.data(), file.b.size(), 33, -118, 2, g, err));
        CHECK(g.ok() && g.samples == 3);
        CHECK(std::fabs(g.at(33.25, -117.75) - 100.0f) < 0.5f);
        CHECK(std::fabs(g.at(33.75, -117.25) - 300.0f) < 0.5f);
        CHECK(std::fabs(g.at(33.75, -117.75) - 0.0f) < 0.5f);
        // the empty cell takes the mean of the whole tile (coarser level)
        CHECK(std::fabs(g.at(33.25, -117.25) - 400.0f / 3.0f) < 0.5f);
        // between cell centres: bilinear
        CHECK(std::fabs(g.at(33.5, -117.5) - (100.0f + 300.0f + 0.0f + 400.0f / 3.0f) / 4.0f) < 0.5f);
        // compressed file: empty grid, no error
        const uint8_t sz[8] = {'7', 'z', 0xBC, 0xAF, 0x27, 0x1C, 0, 0};
        CHECK(scen::read_dsf_elevation_mem(sz, 8, 33, -118, 2, g, err) && !g.ok());
        // raster marker vertices are ignored
        scen::ElevAccum acc(33, -118, 4);
        acc.add(-117.5, 33.5, -32768.0);
        CHECK(!acc.finish().ok());
        acc.add(-117.5, 33.5, 50.0);
        CHECK(acc.finish().ok() && std::fabs(acc.finish().at(33.1, -117.9) - 50.0f) < 1e-3f);
    }
    // --- regional lamp mix
    {
        auto la = lamps::region_mix(34.05, -118.25), moscow = lamps::region_mix(55.75, 37.6), london = lamps::region_mix(51.5, -0.12);
        auto rome = lamps::region_mix(41.9, 12.5), berlin = lamps::region_mix(52.5, 13.4), tokyo = lamps::region_mix(35.7, 139.7);
        CHECK(la.res_hps < 0.1f && moscow.res_hps > 0.6f);
        CHECK(std::string(rome.name) == "Italy" && std::string(berlin.name).find("Germany") == 0 && std::string(tokyo.name) == "Japan/Korea");
        CHECK(std::string(london.name).rfind("London", 0) == 0);
        CHECK(std::string(lamps::region_mix(40.4, -3.7).name) == "Iberia" && std::string(lamps::region_mix(48.85, 2.35).name) == "France");
        CHECK(std::string(lamps::region_mix(30.05, 31.25).name) == "Egypt" && lamps::region_mix(-23.55, -46.63).res_hps < 0.2f);
        for (auto m : {la, moscow, london, rome, berlin, tokyo}) CHECK(m.res_hps + m.res_3000 + m.res_cool <= 1.0f && m.hwy_hps <= 1.0f);
        // Cities convert side streets before highways, so no region may have more sodium on residential streets.
        for (double lat = -50; lat <= 70; lat += 2.5)
            for (double lon = -175; lon <= 175; lon += 2.5) { auto m = lamps::region_mix(lat, lon); CHECK(m.hwy_hps >= m.res_hps); }
    }
    CHECK(scen::lamp_kind_for("lib/street/streetlights/HighwayRampLight_01.obj") == scen::LAMP_HIGHWAY);
    // --- lamp head on the arm: road heading north, lamp on the left turned 90 deg clockwise (X-Plane's
    // residential rule): the head (2.64 m forward in the model) hangs out to the east, over the road.
    {
        lamps::LampHead h{0.0f, 7.56f, -2.64f, true};
        double de, dn;
        lamps::head_offset(h, 0.0, 1.0, 90.0f, de, dn);
        CHECK(std::abs(de - 2.64) < 0.01 && std::abs(dn) < 0.01);
        lamps::head_offset(h, 0.0, 1.0, -90.0f, de, dn);   // right-side rule: towards the west, over the road
        CHECK(std::abs(de + 2.64) < 0.01 && std::abs(dn) < 0.01);
        lamps::head_offset(h, 1.0, 0.0, 0.0f, de, dn);     // no turn: along the road
        CHECK(std::abs(de - 2.64) < 0.01 && std::abs(dn) < 0.01);
    }

    std::printf(g_fail ? "scenery: %d failures\n" : "scenery: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
