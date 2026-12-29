// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Unit tests: DSF network reader (synthetic file), .net lamp-rule parser, lamp placer, noise equalisation.
#include "lamps/placer.h"
#include "lamps/streets.h"
#include "scenery/airports.h"
#include "scenery/dsf.h"
#include "scenery/netdef.h"
#include "scenery/scenery.h"

#include <cmath>
#include <filesystem>
#include <fstream>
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
    // Water from the base mesh. This tile (34-35 N, 118-117 W: San Gabriel Mountains, Mojave) is nearly all
    // land; its neighbour +33-119 holds Santa Monica Bay, the Palos Verdes coast and the open Pacific.
    scen::ElevGrid g2;
    scen::WaterMask wm;
    CHECK(scen::read_dsf_terrain_file(path, 34, -118, 64, g2, 512, 1000.0, wm, err) && wm.ok());
    std::printf("global dsf: +34-118 water %zu triangles, %.1f %% of the tile\n", wm.water_tris, wm.water_share() * 100);
    CHECK(wm.water_share() < 0.03);
    std::string coast = path;
    size_t at = coast.rfind("+34-118.dsf");
    if (at != std::string::npos) {
        coast.replace(at, 11, "+33-119.dsf");
        if (scen::read_dsf_terrain_file(coast, 33, -119, 64, g2, 512, 1000.0, wm, err) && wm.ok()) {
            std::printf("global dsf: +33-119 water %zu triangles, %.1f %% of the tile; bay %d, open sea %d, downtown %d, LAX %d, Long Beach %d\n", wm.water_tris,
                        wm.water_share() * 100, wm.at(33.90, -118.55), wm.at(33.3, -118.9), wm.at(33.99, -118.30), wm.at(33.94, -118.40), wm.at(33.80, -118.15));
            CHECK(wm.water_share() > 0.3 && wm.water_share() < 0.9);
            CHECK(wm.at(33.90, -118.55) == 2 && wm.at(33.3, -118.9) == 2);                               // bay, open Pacific
            CHECK(wm.at(33.99, -118.30) == 0 && wm.at(33.94, -118.40) == 0 && wm.at(33.80, -118.15) == 0);  // LA, LAX, Long Beach
        } else std::printf("global dsf: +33-119 not installed, coast check skipped\n");
    }
    std::printf(g_fail ? "scenery_global_dsf: %d failures\n" : "scenery_global_dsf: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}

int main(int argc, char** argv) {
    if (argc > 1) return global_dsf(argv[1]);
    // --- library.txt: which file a virtual path stands for
    {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "lumengrid_test_library";
        std::error_code ec;
        fs::remove_all(root, ec);
        auto put = [&](const std::string& path, const std::string& text) {
            fs::create_directories((root / path).parent_path());
            std::ofstream(root / path, std::ios::binary) << text;
        };
        for (const char* f : {"Custom Scenery/First/a.obj", "Custom Scenery/First/right.obj", "Custom Scenery/First/left.obj", "Custom Scenery/First/two words.obj", "Custom Scenery/First/roads.net",
                              "Custom Scenery/Second/a.obj", "Custom Scenery/Second/backup.obj", "Custom Scenery/Second/only.obj", "Resources/default scenery/lib/a.obj", "Resources/default scenery/lib/backup.obj"}) put(f, "x");
        put("Custom Scenery/First/library.txt",
            "I\r\n800\r\nLIBRARY\r\n# EXPORT lib/comment.obj a.obj\r\nREGION_DEFINE box\r\nREGION_RECT 5 45 8 47\r\nREGION_DEFINE driving_left\r\nREGION_BITMAP traffic.png\r\n"
            "REGION_DEFINE driving_right\r\nREGION_BITMAP traffic.png\r\nREGION_DEFINE odd\r\nREGION_BITMAP climate.png\r\n"
            "EXPORT lib/spaces.obj   two words.obj  \r\n\tEXPORT_EXTEND lib\\slash.obj sub\\..\\a.obj\r\nEXPORT_RATIO 0.5 lib/ratio.obj a.obj\r\nEXPORT lib/gone.obj missing.obj\r\nEXPORT lib/tree.for a.for\r\nEXPORT lib/short.obj\r\n"
            "EXPORTS lib/typo.obj a.obj\r\nEXPORT lib/g10/roads.net roads.net\r\nREGION box\r\nEXPORT lib/a.obj a.obj\r\nREGION driving_left\r\nEXPORT lib/side.obj left.obj\r\nREGION driving_right\r\nEXPORT lib/side.obj right.obj\r\n"
            "REGION odd\r\nEXPORT lib/odd.obj a.obj\r\nREGION nobody\r\nEXPORT lib/nobody.obj a.obj\r\n");
        put("Custom Scenery/Second/library.txt", "I\n800\nLIBRARY\nEXPORT lib/a.obj a.obj\nEXPORT_BACKUP lib/backup.obj backup.obj\nEXPORT lib/gone.obj only.obj\nEXPORT lib/ground.pol x.pol\n");
        put("Resources/default scenery/lib/library.txt", "A\n800\nLIBRARY\n\nEXPORT lib/a.obj a.obj\nEXPORT lib/backup.obj backup.obj\n");
        const std::string r = root.generic_u8string() + "/", one = r + "Custom Scenery/First/", two = r + "Custom Scenery/Second/", std_ = r + "Resources/default scenery/lib/";
        scen::Library lib;
        CHECK(lib.resolve("lib/a.obj", 0, 0).empty());  // nothing read yet
        lib.load({one, two}, r);
        CHECK(lib.size() == 17);  // all of them, also those of no use here
        CHECK(lib.resolve("lib/a.obj", 46, 6) == one + "a.obj" && lib.resolve("lib/a.obj", 40, 6) == two + "a.obj");  // in the box, and outside it
        CHECK(lib.resolve("lib/side.obj", 51.5, -0.5) == one + "left.obj" && lib.resolve("lib/side.obj", 48.8, 2.3) == one + "right.obj");
        CHECK(lib.resolve("lib/spaces.obj", 0, 0) == one + "two words.obj" && lib.resolve("lib/ratio.obj", 0, 0) == one + "a.obj" && lib.resolve("lib/g10/roads.net", 0, 0) == one + "roads.net");
        CHECK(lib.resolve("lib/slash.obj", 0, 0) == one + "sub/../a.obj" || lib.resolve("lib/slash.obj", 0, 0).empty());  // (some systems want sub to exist)
        CHECK(lib.resolve("lib\\ratio.obj", 0, 0) == one + "a.obj");
        CHECK(lib.resolve("lib/gone.obj", 0, 0) == two + "only.obj");  // the first file is missing
        CHECK(lib.resolve("lib/backup.obj", 0, 0) == std_ + "backup.obj");  // a backup only when nobody else has it
        for (const char* v : {"lib/comment.obj", "lib/short.obj", "lib/typo.obj", "lib/odd.obj", "lib/nobody.obj", "lib/never.obj", ""}) CHECK(lib.resolve(v, 46, 6).empty());
        fs::remove_all(root, ec);
    }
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
        // Ship routes (simHeaven X-World "net2-ships"): boats as cars -> a waterway, never a road. A road type
        // whose lanes mix cars and a car ferry stays a road.
        scen::NetDef n3;
        CHECK(scen::parse_net("A\n800\nROADS\nCAR_MODEL simheaven/ships/sea_ferry.obj\nCAR_MODEL lib/cars/car.obj\n"
                              "ROAD_TYPE 8401 2 128 0 1 1 1\nCAR_DRAPED 0 25.0 6.0 0.001 0\nCAR_DRAPED 1 -25.0 6.0 0.001 0\n"
                              "OBJECT_DRAPED DIST lib/g10/streetlights/ResLt1V2.obj 2 2 0 0 40 40 15 0 0\n"
                              "ROAD_TYPE 9 10 10 0 1 1 1\nCAR_DRAPED 0 2.0 13 0 1\nCAR_DRAPED 1 2.0 13 0 0\n", n3));
        CHECK(n3.resolve(8401) && n3.resolve(8401)->waterway && !n3.resolve(8401)->cars && n3.resolve(8401)->lamps.empty());
        CHECK(n3.waterways == 1 && n3.lamp_rules == 0 && n3.resolve(9) && n3.resolve(9)->cars && !n3.resolve(9)->waterway);
        // Freeways only exist as raised types: "nothing" (0) at ground level, the real type higher up. They used to
        // resolve to nothing, so no freeway had lamps. Lanes are counted once, however many car models use them.
        scen::NetDef n4;
        CHECK(scen::parse_net("A\n800\nROADS\nCAR_MODEL lib/cars/car.obj\nCAR_MODEL lib/cars/truck.obj\n"
                              "ROAD_DRAPED 0 100 0.1 0\nROAD_DRAPE_CHOICE 0.0 0\nROAD_DRAPE_CHOICE 0.0 0\nROAD_DRAPE_CHOICE 8.0 10003\nROAD_DRAPE_CHOICE 150.0 10005\n"
                              "ROAD_DRAPED 0 82 0.1 0\nROAD_DRAPE_CHOICE 0.0 8201\nROAD_DRAPE_CHOICE 7.0 8203\n"
                              "ROAD_TYPE 10003 17.25 32 0 1 1 1\nCAR_GRADED 0 5.0 45 0.02 0\nCAR_GRADED 0 5.0 40 0.02 1\nCAR_GRADED 0 8.5 45 0.02 0\n"
                              "OBJECT_GRADED DIST lib/g10/streetlights/HwyLt1BarMnt.obj 14 14 -90 -90 96 96 10 10 2 2\n"
                              "ROAD_TYPE 8201 8 32 0 1 1 1\nCAR_DRAPED 0 2.0 11 0.02 0\nCAR_DRAPED 0 2.0 11 0.02 1\nCAR_DRAPED 1 6.0 11 0.02 0\nCAR_DRAPED 1 6.0 11 0.02 1\n"
                              "ROAD_TYPE 30 14.5 32 0 1 1 1\nCAR_DRAPED 0 2.0 22 0.02 0\nCAR_DRAPED 1 6.0 22 0.02 1\n"
                              "ROAD_TYPE 150 10 32 0 1 1 1\nCAR_DRAPED 0 2.0 50 0.02 2\n", n4));
        CHECK(n4.resolve(100) && n4.resolve(100)->lamps.size() == 1 && n4.resolve(100)->lanes == 2 && n4.resolve(100)->cls == scen::ROAD_MOTORWAY);
        CHECK(n4.resolve(82) && n4.resolve(82)->lanes == 2 && n4.resolve(82)->cls == scen::ROAD_SIDE);
        CHECK(n4.resolve(30) && n4.resolve(30)->cls == scen::ROAD_MAIN);
        CHECK(n4.resolve(150) && !n4.resolve(150)->cars && !n4.resolve(150)->waterway);  // tracks are not streets
        CHECK(scen::is_boat_model("simheaven/ships/inland.obj") && scen::is_boat_model("lib/Boats/Yacht.obj") && !scen::is_boat_model("lib/cars/sedan.obj"));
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

    // --- a header longer than 64 KB (simHeaven's landmark packs over Germany: up to 143 KB of exclusion zones) is read
    // whole: cut off, the overlay was taken for the ground itself, and every far lamp of the tile sat at 0 m.
    {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "lumengrid_test_header";
        fs::remove_all(root);
        auto write_dsf = [&](const char* pack, const Buf& props) {
            Buf f; for (const char* c = "XPLNEDSF"; *c; ++c) f.u8((uint8_t)*c);
            f.u32(1); f.raw(atom("HEAD", atom("PROP", props))); f.raw(defn);
            for (int i = 0; i < 16; ++i) f.u8(0);
            const fs::path dir = root / pack / "Earth nav data" / "+50+000";
            fs::create_directories(dir);
            std::ofstream(dir / "+51+006.dsf", std::ios::binary).write((const char*)f.b.data(), (std::streamsize)f.b.size());
            return (root / pack).string() + "/";
        };
        Buf big; big.str("sim/overlay"); big.str("1");
        for (int i = 0; i < 4000; ++i) { big.str("sim/exclude_obj"); big.str("6.100000/51.100000/6.200000/51.200000"); }
        big.str("sim/exclude_net"); big.str("6.7/51.2/6.8/51.3");  // last, far past the first 64 KB
        Buf mesh; mesh.str("sim/west"); mesh.str("6");
        CHECK(big.b.size() > 150000);
        const std::vector<std::string> packs = {write_dsf("landmarks", big), write_dsf("mesh", mesh)};
        const std::string f = "Earth nav data/+50+000/+51+006.dsf";
        scen::DsfNet h;
        std::string e;
        CHECK(scen::read_dsf_header_file(packs[0] + f, h, e) && h.overlay && h.exclude_net.size() == 1);
        CHECK(scen::read_dsf_header_file(packs[1] + f, h, e) && !h.overlay);
        CHECK(scen::base_mesh_path(51, 6, packs) == packs[1] + f);
        // A header cut off by the end of the file is an error, not "this is the ground".
        fs::resize_file(fs::u8path(packs[0] + f), 100000);
        CHECK(!scen::read_dsf_header_file(packs[0] + f, h, e) && !e.empty());
        CHECK(scen::base_mesh_path(51, 6, packs) == packs[1] + f);
        fs::remove_all(root);
    }

    // --- placement: 1 km road, 40 m spacing, 15 m / 12 m end offsets, FREQ band 0..1 -> every slot
    tn.defs.push_back(std::make_shared<scen::NetDef>(net));
    std::vector<lamps::RoadLamp> out;
    lamps::PlaceStats st;
    lamps::PlaceOptions lit_opt;  // a lone road in the USA is dark between towns by default (1.2): ask for it lit
    lit_opt.country = lit_opt.motorway = 1;
    lamps::place_lamps(tn, [](double, double) { return true; }, out, st, nullptr, lit_opt);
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
        CHECK(lamps::rural_roads_dark(48.1, 11.6) && lamps::rural_roads_dark(34.0, -118.2) && !lamps::rural_roads_dark(35.7, 139.7));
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
        // A village street (lit road type) in Europe: dark when its own pack holds only this one street, lit when
        // another pack holds the village's other streets in the same cells (built-up counted over all packs).
        scen::TileNetworks vil = te;
        vil.dsf.chains[0].subtype = 7;
        auto withcars = std::make_shared<scen::NetDef>(*te.defs[0]);  // a street with cars, as nearly all lit types are
        withcars->types[701].cars = true;
        vil.defs[0] = withcars;
        o3.clear();
        lamps::place_lamps(vil, [](double, double) { return true; }, o3, s3);
        CHECK(count(o3, true) == 0);
        scen::TileNetworks grid = vil;  // 1.6 km of side streets in each cell along the road
        grid.dsf.pts.clear();
        grid.dsf.chains.clear();
        for (int k = 0; k < 40; ++k) {
            double la = te.dsf.pts[0].lat + 0.0005 + 0.0001 * (k % 4), lo0 = te.dsf.pts[0].lon + 0.0002 * k;
            uint32_t first = (uint32_t)grid.dsf.pts.size();
            grid.dsf.pts.push_back({lo0, la});
            grid.dsf.pts.push_back({lo0 + 0.0005, la + 0.0003});
            scen::Chain c = vil.dsf.chains[0];
            c.first = first;
            c.count = 2;
            grid.dsf.chains.push_back(c);
        }
        // The same town's main road, on which the road file has no lamps: lit too, about every 45 m.
        {
            scen::TileNetworks mr = vil;
            auto dark_main = std::make_shared<scen::NetDef>(*withcars);
            dark_main->types[701].lamps.clear();
            dark_main->types[701].cls = scen::ROAD_MAIN;
            mr.defs[0] = dark_main;
            auto bm2 = lamps::built_map({mr, grid});
            o3.clear();
            lamps::place_lamps(mr, [](double, double) { return true; }, o3, s3, nullptr, {}, &bm2);
            size_t np = 0;
            for (const auto& l : o3) np += l.kind == scen::LAMP_PRIMARY && !l.far_only;
            CHECK(np >= 5 && np <= 20);  // only the stretch inside the town
        }
        std::vector<scen::TileNetworks> both = {vil, grid};
        auto bm = lamps::built_map(both);
        o3.clear();
        lamps::place_lamps(vil, [](double, double) { return true; }, o3, s3, nullptr, {}, &bm);
        CHECK(count(o3, true) >= 5);

        // Streets put together from their pieces (lamps/streets.h): a 3 x 3 km town, a side street every 100 m east-west
        // and every 200 m north-south, one of them (the middle one) a main road; every piece ends at a junction.
        scen::TileNetworks town = vil;
        auto two = std::make_shared<scen::NetDef>(*withcars);
        town.defs = {withcars, two};
        two->types[701].cls = scen::ROAD_MAIN;
        town.dsf.net_defs.push_back("main.net");
        town.dsf.pts.clear();
        town.dsf.chains.clear();
        const double la0 = 48.30, lo0 = 11.30, dla = 100 / 110574.0, dlo = 100 / (111320.0 * std::cos(48.3 * 0.017453292519943295));
        auto piece = [&](int x0, int y0, int x1, int y1, uint32_t def) {
            scen::Chain c = vil.dsf.chains[0];
            c.def = def; c.first = (uint32_t)town.dsf.pts.size(); c.count = 2;
            town.dsf.pts.push_back({lo0 + x0 * dlo, la0 + y0 * dla});
            town.dsf.pts.push_back({lo0 + x1 * dlo, la0 + y1 * dla});
            town.dsf.chains.push_back(c);
        };
        for (int y = 0; y <= 30; ++y)
            for (int x = 0; x < 30; x += 2) (x & 2) ? piece(x + 2, y, x, y, y == 15) : piece(x, y, x + 2, y, y == 15);  // every other piece runs backwards
        const size_t ew = town.dsf.chains.size();
        for (int x = 0; x <= 30; x += 2) for (int y = 0; y < 30; ++y) piece(x, y, x, y + 1, 0);
        lamps::Streets st = lamps::find_streets(town);
        CHECK(st.length.size() == 31 + 16);  // straight on through every junction: whole streets
        for (float L : st.length) CHECK(std::fabs(L - 3000) < 30);
        bool ends_meet = true;
        for (size_t i = 0; i + 1 < ew; ++i)
            if (st.part[i].street == st.part[i + 1].street) ends_meet = ends_meet && std::fabs(std::fabs(st.part[i].from - st.part[i + 1].from) - 200) < 3;
        CHECK(ends_meet);
        // Ranking: the main road stands far from the next one as important; side streets get very different ranks
        // (so they go one after the other), and none ranks closer than the streets really are.
        const auto& main = st.part[15 * 15];
        float lo_gap = 1e9f, hi_gap = 0;
        for (const auto& p : st.part) {
            CHECK(p.gap >= p.block);
            if (p.street != main.street) { lo_gap = std::min(lo_gap, lamps::gap_m(p.gap)); hi_gap = std::max(hi_gap, lamps::gap_m(p.gap)); }
        }
        CHECK(lamps::gap_m(main.gap) > 900 && lo_gap < 150 && hi_gap > 3 * lo_gap);
        // Lamps: numbered so that each fuller set holds the sparser one, evenly along every street.
        auto bt = lamps::built_map({town});
        o3.clear();
        lamps::place_lamps(town, [](double, double) { return true; }, o3, s3, nullptr, notraffic, &bt);
        size_t at[14] = {}, street_lamps = 0;
        for (const auto& l : o3) if (l.kind < lamps::kKindHeadlights) { ++street_lamps; for (int k = 0; k <= l.step && k < 14; ++k) ++at[k]; }
        CHECK(street_lamps > 1500);
        for (int k = 2; k <= 5; ++k) CHECK(at[k + 1] > at[k] * 0.35 && at[k + 1] < at[k] * 0.68);  // each step about half
        CHECK(at[10] < at[2] / 60);  // and they really do get few: no street keeps a lamp for ever
        bool dirs = true;
        for (const auto& l : o3) if (l.kind < lamps::kKindHeadlights) dirs = dirs && (std::min<int>(l.dir, 256 - l.dir) <= 1 || std::abs((int)l.dir - 128) <= 1);
        CHECK(dirs);  // north-south or east-west, as the streets run
    }

    // --- airport ground from apt.dat: a boundary polygon and a runway; the second copy of the same airport
    // (a lower-priority file) is ignored; a runway alone (no boundary) also counts.
    {
        scen::AirportIndex ai;
        std::unordered_map<std::string, bool> seen;
        ai.add_text("I\n1200 Generated\n\n1 100 0 0 TEST Test Field\n"
                    "100 45.00 1 0 0.25 0 2 0 09 33.500 -117.900 0 0 3 0 0 0 27 33.500 -117.860 0 0 3 0 0 0\n"
                    "130 Airport Boundary\n111 33.49 -117.91\n111 33.49 -117.85\n111 33.51 -117.85\n113 33.51 -117.91\n"
                    "1 50 0 0 STRP Strip only\n100 20 3 0 0 0 0 0 18 33.300 -117.500 0 0 0 0 0 0 36 33.290 -117.500 0 0 0 0 0 0\n99\n", seen);
        ai.add_text("1 100 0 0 TEST Duplicate\n130 x\n111 33.0 -118.0\n111 33.0 -117.0\n113 34.0 -117.0\n", seen);
        CHECK(ai.airports == 2 && ai.boundaries == 1 && ai.runways == 2);
        std::vector<uint8_t> m;
        ai.mask(33, -118, lamps::kMaskN, m);
        auto at = [&](double la, double lo) { return m[size_t((la - 33) * lamps::kMaskN) * lamps::kMaskN + size_t((lo + 118) * lamps::kMaskN)]; };
        CHECK(at(33.50, -117.88) == 1 && at(33.505, -117.90) == 1);  // inside the boundary
        CHECK(at(33.53, -117.88) == 0 && at(33.50, -117.80) == 0);   // outside
        CHECK(at(33.295, -117.5) == 1 && at(33.295, -117.49) == 0);  // strip runway, ~120 m each side
        size_t on = 0;
        for (auto c : m) on += c;
        CHECK(on < m.size() / 100);  // the duplicate's huge square was not taken
        // filter: lamps on the airport and on open water go; one on land and a road lamp on near-shore water stay
        lamps::TileMasks tm;
        tm.airport = m;
        tm.water.n = 4; tm.water.lat_s = 33; tm.water.lon_w = -118;
        tm.water.cell = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0};  // west half of the north rows: water
        std::vector<lamps::RoadLamp> v = {{33.50, -117.88, 8, 0, 0, 0, 0}, {33.90, -117.90, 8, 0, 0, 0, 0}, {33.60, -117.90, 8, 0, 0, 0, 0},
                                          {33.60, -117.90, 3, lamps::kKindHouse, 0, 0, 1}, {33.2, -117.2, 8, 0, 0, 0, 0}};
        auto fs = lamps::filter_lamps(v, 0, 33, -118, tm);
        CHECK(fs.airport == 1 && fs.water == 2 && v.size() == 2);
        tm.no_base_mesh = true;
        fs = lamps::filter_lamps(v, 0, 33, -118, tm);
        CHECK(v.empty() && fs.water == 2);  // ocean tile
        // airport centres: first runway's middle; a 1302 datum wins; "off near" zones drop lamps within the radius
        CHECK(ai.centers.count("TEST") && std::fabs(ai.centers["TEST"].lat - 33.5) < 1e-6 && std::fabs(ai.centers["TEST"].lon + 117.88) < 1e-6);
        CHECK(ai.centers.count("STRP") && std::fabs(ai.centers["STRP"].lat - 33.295) < 1e-6);
        scen::AirportIndex a2;
        std::unordered_map<std::string, bool> seen2;
        a2.add_text("1 100 0 0 DATM x\n1302 datum_lat 40.5\n1302 datum_lon -73.5\n"
                    "100 45.00 1 0 0.25 0 2 0 09 40.000 -73.000 0 0 3 0 0 0 27 40.000 -72.960 0 0 3 0 0 0\n"
                    "1 0 0 0 HELI h\n130 b\n111 41.0 -74.0\n111 41.0 -73.98\n113 41.02 -73.98\n", seen2);
        CHECK(std::fabs(a2.centers["DATM"].lat - 40.5) < 1e-9 && std::fabs(a2.centers["DATM"].lon + 73.5) < 1e-9);
        CHECK(std::fabs(a2.centers["HELI"].lat - 41.01) < 1e-9);  // boundary only
        {  // read from a file in blocks of any size: the same as in one go (1.2 lost the airport at each block edge)
            const std::string txt = "I\r\n1200 Generated\r\n\r\n1 100 0 0 DATM x\r\n1302 datum_lat 40.5\r\n1302 datum_lon -73.5\r\n"
                "100 45.00 1 0 0.25 0 2 0 09 40.000 -73.000 0 0 3 0 0 0 27 40.000 -72.960 0 0 3 0 0 0\r\n120 line\r\n111 1 1\r\n113 1 2\r\n"
                "130 b\r\n111 41.0 -74.0\r\n112 41.0 -73.98 41 -73.9\r\n111 41.01 -73.97\r\n113 41.02 -73.98\r\n111 41.005 -73.99\r\n113 41.006 -73.98\r\n"
                "1 0 0 0 DATM twice\n130 b\n111 43.0 -74.0\n111 43.0 -73.98\n113 43.02 -73.98\n17 0 0 0 HELI h\n130 b\n111 42.0 -74.0\n111 42.0 -73.98\n115 42.02 -73.98";
            const std::string f = (std::filesystem::temp_directory_path() / "lumengrid_apt_blocks.dat").u8string();
            FILE* fp = std::fopen(f.c_str(), "wb");
            CHECK(fp && std::fwrite(txt.data(), 1, txt.size(), fp) == txt.size() && std::fclose(fp) == 0);
            scen::AirportIndex whole;
            std::unordered_map<std::string, bool> s0;
            whole.add_text(txt, s0);
            CHECK(whole.airports == 2 && whole.runways == 1 && whole.boundaries == 2 && whole.polys.size() == 3);
            int same = 0;
            for (size_t blk = 1; blk <= txt.size() + 1; ++blk) {
                scen::AirportIndex x;
                std::unordered_map<std::string, bool> s1;
                bool ok = x.add_file(f, s1, blk) && x.airports == whole.airports && x.runways == whole.runways && x.boundaries == whole.boundaries &&
                          x.polys.size() == whole.polys.size() && x.centers.size() == whole.centers.size() && x.by_tile.size() == whole.by_tile.size();
                for (size_t i = 0; ok && i < x.polys.size(); ++i) {
                    ok = x.polys[i].pts.size() == whole.polys[i].pts.size();
                    for (size_t k = 0; ok && k < x.polys[i].pts.size(); ++k)
                        ok = x.polys[i].pts[k].lat == whole.polys[i].pts[k].lat && x.polys[i].pts[k].lon == whole.polys[i].pts[k].lon;
                }
                for (auto& [k, c] : whole.centers) ok = ok && x.centers.count(k) && x.centers[k].lat == c.lat && x.centers[k].lon == c.lon;
                same += ok;
            }
            CHECK(same == (int)txt.size() + 1);
            std::filesystem::remove(std::filesystem::u8path(f));
        }
        {  // parsed index saved and read back (1.2 airport cache): same masks and centres; other key refused
            const std::string f = (std::filesystem::temp_directory_path() / "lumengrid_apt_test.lga").u8string();
            CHECK(ai.save(f, "k1"));
            scen::AirportIndex b, c;
            CHECK(!c.load(f, "k2") && c.polys.empty());
            CHECK(b.load(f, "k1") && b.polys.size() == ai.polys.size() && b.airports == ai.airports && b.centers.size() == ai.centers.size() &&
                  b.by_tile.size() == ai.by_tile.size());
            std::vector<uint8_t> m1, m2;
            ai.mask(33, -118, 64, m1);
            b.mask(33, -118, 64, m2);
            CHECK(m1 == m2 && std::count(m1.begin(), m1.end(), 1) > 0);
            CHECK(std::fabs(b.centers["TEST"].lat - 33.5) < 1e-9);
            std::filesystem::remove(std::filesystem::u8path(f));
        }
        std::vector<lamps::RoadLamp> z = {{33.50, -117.88, 8, 0, 0, 0, 0}, {33.53, -117.88, 8, 0, 0, 0, 0}, {33.60, -117.88, 8, 0, 0, 0, 0}};
        CHECK(lamps::filter_zones(z, 0, {{33.5, -117.88, 5000}}) == 2 && z.size() == 1 && z[0].lat == 33.60);  // 3.3 km in, 11 km out
        CHECK(lamps::filter_zones(z, 0, {}) == 0 && z.size() == 1);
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

        // Water mask: the same pool, terrain 0 = land, 1 = terrain_Water. One water triangle covering the
        // north-west half of the tile (corners SW, NE, NW), drawn as a range and again cross-pool.
        Buf pool4;
        const uint16_t lon4[3] = {0, 65535, 0}, lat4[3] = {0, 65535, 65535}, z4[3] = {0, 0, 0};
        pool4.u32(3); pool4.u8(5);
        const uint16_t* pl4[5] = {lon4, lat4, z4, z4, z4};
        for (int p = 0; p < 5; ++p) { pool4.u8(0); for (int i = 0; i < 3; ++i) pool4.u16(pl4[p][i]); }
        Buf geod4;
        geod4.raw(atom("POOL", pool4));
        geod4.raw(atom("SCAL", scal));
        Buf tert; tert.str("lib/land.ter"); tert.str("terrain_Water");
        Buf cmd4;
        cmd4.u8(1); cmd4.u16(0);            // pool 0
        cmd4.u8(3); cmd4.u8(0); cmd4.u8(16); cmd4.u8(25); cmd4.u16(0); cmd4.u16(3);  // land patch: same triangle, ignored
        cmd4.u8(3); cmd4.u8(1); cmd4.u8(17); cmd4.u8(1);                            // water patch (physical)
        cmd4.u8(24); cmd4.u8(3); for (int i = 0; i < 3; ++i) { cmd4.u16(0); cmd4.u16((uint16_t)i); }
        Buf f4;
        for (char c : std::string("XPLNEDSF")) f4.u8((uint8_t)c);
        f4.u32(1);
        f4.raw(atom("DEFN", atom("TERT", tert)));
        f4.raw(atom("GEOD", geod4));
        f4.raw(atom("CMDS", cmd4));
        for (int i = 0; i < 16; ++i) f4.u8(0);
        scen::WaterMask wm;
        CHECK(scen::read_dsf_terrain_mem(f4.b.data(), f4.b.size(), 33, -118, 4, g, 64, 5000.0, wm, err) && wm.ok());
        CHECK(wm.at(33.9, -117.9) == 2);                 // deep inside the water half
        CHECK(wm.at(33.5, -117.52) == 1);                // water, next to the diagonal shore
        CHECK(wm.at(33.1, -117.1) == 0);                 // land half
        CHECK(std::fabs(wm.water_share() - 0.5) < 0.05);
        // Exact ground: only patches X-Plane stands on (physical), its corners and any point between them.
        {
            Buf pool5;  // SW 100 m, NE 300 m, NW 0 m, SE 1000 m
            const uint16_t lon5[4] = {0, 65535, 0, 65535}, lat5[4] = {0, 65535, 65535, 0}, z5[4] = {100, 300, 0, 1000};
            pool5.u32(4); pool5.u8(5);
            const uint16_t* pl5[5] = {lon5, lat5, z5, z5, z5};
            for (int p = 0; p < 5; ++p) { pool5.u8(0); for (int i = 0; i < 4; ++i) pool5.u16(pl5[p][i]); }
            Buf geod5;
            geod5.raw(atom("POOL", pool5));
            geod5.raw(atom("SCAL", scal));
            auto mesh_of = [&](uint8_t flags, int op) {
                Buf cmd;
                cmd.u8(1); cmd.u16(0); cmd.u8(3); cmd.u8(0);
                cmd.u8((uint8_t)op); cmd.u8(flags);
                if (op == 18) for (int i = 0; i < 8; ++i) cmd.u8(0);
                cmd.u8(23); cmd.u8(6); for (int i : {0, 1, 2, 0, 3, 1}) cmd.u16((uint16_t)i);
                Buf f;
                for (char c : std::string("XPLNEDSF")) f.u8((uint8_t)c);
                f.u32(1);
                f.raw(atom("DEFN", atom("TERT", tert)));
                f.raw(atom("GEOD", geod5));
                f.raw(atom("CMDS", cmd));
                for (int i = 0; i < 16; ++i) f.u8(0);
                scen::GroundMesh me;
                CHECK(scen::read_dsf_terrain_mem(f.b.data(), f.b.size(), 33, -118, 4, g, 64, 5000.0, wm, err, &me) && wm.water_share() == 0);
                return me;
            };
            for (int op : {17, 18}) {
                const scen::GroundMesh me = mesh_of(1, op);
                CHECK(me.tri.size() == 6);
                std::vector<float> h;
                me.heights(33, -118, {{-118, 33}, {-117.001, 33.999}, {-117.999, 33.998}, {-117.5, 33.5}, {-117.75, 33.75}, {-117.25, 33.5}, {-116.5, 33.5}}, h);
                CHECK(std::fabs(h[0] - 100) < 0.1f && std::fabs(h[1] - 300) < 2 && std::fabs(h[2] - 0) < 2 && std::fabs(h[3] - 200) < 0.1f);
                CHECK(std::fabs(h[4] - 100) < 0.1f);   // 0.25 east, 0.75 north: 100 + 0.25 * 300 - 0.75 * 100
                CHECK(std::fabs(h[5] - 425) < 0.1f);   // 0.75 east, 0.5 north: 100 + 0.75 * 900 - 0.5 * 700
                CHECK(std::isnan(h[6]));                // another tile
            }
            CHECK(mesh_of(2, 17).tri.empty());  // drawn over the ground
        }
        // a mesh without water terrain: an all-land mask
        CHECK(scen::read_dsf_terrain_mem(file.b.data(), file.b.size(), 33, -118, 2, g, 64, 1000.0, wm, err) && wm.water_share() == 0);
    }
    // --- regional lamp mix
    {
        auto la = lamps::region_mix(34.05, -118.25), moscow = lamps::region_mix(55.75, 37.6), london = lamps::region_mix(51.5, -0.12);
        auto rome = lamps::region_mix(41.9, 12.5), berlin = lamps::region_mix(52.5, 13.4), tokyo = lamps::region_mix(35.7, 139.7);
        CHECK(la.res_hps < 0.1f && moscow.res_hps < 0.5f && lamps::region_mix(55.0, 82.9).res_hps > 0.6f);  // Moscow's LED programme, Novosibirsk
        CHECK(std::string(rome.name) == "Italy" && std::string(berlin.name).find("Germany") == 0 && std::string(tokyo.name) == "Japan");
        CHECK(la.res_2700 > 0 && lamps::region_mix(48.85, 2.35).res_2700 > 0 && lamps::region_mix(1.3, 103.8).res_hps < 0.05f);
        CHECK(lamps::heritage_centre(48.857, 2.35) && !lamps::heritage_centre(48.80, 2.10));
        CHECK(lamps::night_policy(48.86, 2.35).off == 0 && lamps::night_policy(47.0, 2.0).off > 0.3f);  // Paris stays lit, rural France not
        CHECK(lamps::night_policy(50.47, 4.87).hwy_off > 0 && lamps::night_policy(50.94, 6.96).off < 0.3f);  // Wallonia motorways; Cologne is not French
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
