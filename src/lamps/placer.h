// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Turns road chains + .net lamp rules into individual street lamps (lat/lon + attributes).
// Deterministic: the same scenery always gives the same lamps (seeded hashes, no global RNG).
#include "scenery/scenery.h"

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace lg::lamps {

struct RoadLamp {
    double lat, lon;
    float head_m;      // lamp head height above ground
    uint8_t kind;      // scen::LampKind
    uint8_t color;     // 0 HPS, 1 LED 3000 K, 2 LED 4000 K, 3 LED cool 5000-5700 K
    uint8_t level;     // 0..3 brightness variant
    uint8_t far_only;  // 1 = not drawn in the nearest band (X-Plane draws its own cars and buildings up close)
    // Its street (lamps/streets.h): what decides from how far away it is still drawn.
    uint8_t road = 0;    // scen::RoadClass
    uint8_t dir = 0;     // bearing of the street, 0-255 = 0-180 degrees
    uint8_t step = 0;    // place in the every-2nd, 4th, 8th... numbering along the street
    uint8_t gap = 0, block = 0;  // distance between streets at least as important, and between all streets (gap_code)
};
// Light kinds beyond scen::LampKind (street lamps 0-2): far traffic and roadside commercial lighting.
// Also: house and window light in built-up areas, and high-mast lighting at motorway junctions.
// Heritage lanterns (historic centres) and Japanese security lights (residential streets on utility poles).
constexpr uint8_t kKindHeadlights = 3, kKindTaillights = 4, kKindLot = 5, kKindHouse = 6, kKindMast = 7, kKindLantern = 8, kKindSecurity = 9, kNumKinds = 10;
// Lamp colours as RoadLamp::color: 0 HPS, 1 LED 3000 K, 2 LED 4000 K, 3 cool LED, 4 headlights, 5 tail lights,
// 6 house light, 7 LED 2700 K.
constexpr uint8_t kColor2700 = 7;

struct PlaceStats { size_t chains = 0, chains_with_rules = 0, candidates = 0, lamps = 0; double road_km = 0; };

// Smooth multi-octave noise in [0,1], equalised so that a band [lo,hi) is chosen with probability
// hi - lo, like X-Plane's OBJECT_FREQ bands are meant to be.
float freq_noise(double x_m, double y_m, const float prd[4], const float amp[4]);

// Share of each lamp technology in a region (2026 estimate from published conversion programmes:
// docs/01-research-spike.md section 3). Residential: HPS, LED 3000 K, cool LED 5000-5700 K, rest LED 4000 K. Highways: HPS, rest LED 4000 K.
// res_2700: share of warm 2700 K LED (France's 2018 order, LA County), taken from the LED part like the others.
// lots: amount of roadside car-park and forecourt lighting (US-style strips: 1; Europe and Japan: about half,
// Falchi et al. 2019: US cities emit ~3x the light per person). Values and sources: docs/05-real-world-sources.md.
struct RegionMix { float res_hps, res_3000, res_cool, hwy_hps; const char* name; float res_2700 = 0, lots = 1; };  // rest of LED: 4000 K
RegionMix region_mix(double lat, double lon);
// Late-night practice (about 00:30-05:00 local), by commune-sized district (~3 km), as councils decide it:
//  off: share of districts whose small-street lamps go dark (France, UK counties), half: share of the lamps in
//  such a district that go (0.5: every other lamp, German "Halbnachtschaltung"), dim: share of LED lamps
//  dimmed, hwy_off: share of motorway lamps switched off (Wallonia, Netherlands). Big cities keep their
//  streets lit (off = 0). docs/05 section 7.
struct NightPolicy { float off, dim, half = 1, hwy_off = 0; };
NightPolicy night_policy(double lat, double lon);
// Historic centres where a share of the side-street lamps are heritage lanterns (warm 2700 K, lower, dimmer).
bool heritage_centre(double lat, double lon);

// Where a lamp model's light sits, in the model's own frame (x right, y up, -z forward), as X-Plane's
// street lamp OBJs give it: e.g. the cantilever lamps at 7.56 m up, 2.64 m out on the arm.
// light: which of X-Plane's named street lights it uses (kXpLightNames, 0 = another or none); for a lamp rule
// (its model and alternatives) `lights` lists those of each variant, one picked per lamp.
struct LampHead {
    float x = 0, y = 0, z = 0;
    bool ok = false;
    uint8_t light = 0;
    uint8_t lights[8] = {};
    uint8_t nlights = 0;
};
// Reads the first LIGHT_NAMED / LIGHT_PARAM / LIGHT_CUSTOM position from an OBJ file.
LampHead read_lamp_head(const std::string& obj_path);
// X-Plane's own street-lamp lights (names from lights.txt as its road lamp models use them). A placed lamp
// keeps the id of the light its X-Plane model shows (RoadLamp::level bits 2-6), so ours can take over where
// X-Plane's lamp fades (750 m) with the same intensity and colour. Fixed order: ids are stored in the cache.
constexpr int kNumXpLights = 29;
extern const char* const kXpLightNames[kNumXpLights];
int xp_light_id(const char* name);
inline int lamp_xp_light(uint8_t level) { return level >> 2; }
// Light position of the head relative to the pole base, in metres: east, north, up. The model faces along the
// road turned clockwise by `angle_deg`, as X-Plane's OBJECT_GRADED/DRAPED place it.
void head_offset(const LampHead& h, double dir_e, double dir_n, float angle_deg, double& de, double& dn);

// Which lights to place (menu options). Lamps outside built-up areas: -1 auto (by region: dark in Europe, where
// motorways and country roads are mostly unlit between towns; lit elsewhere, as X-Plane's road types are), 0 off, 1 on.
struct PlaceOptions {
    int8_t motorway = -1, country = -1;
    // Amounts, 0 = none, 1 = normal, up to 2 = double (settings sliders). extras: car parks and junction high masts.
    float traffic = 1.0f, houses = 1.0f, extras = 1.0f;
    bool operator==(const PlaceOptions& o) const {
        return motorway == o.motorway && country == o.country && traffic == o.traffic && houses == o.houses && extras == o.extras;
    }
};
// True where roads between towns are mostly unlit (Europe).
bool rural_roads_dark(double lat, double lon);
// Road density per ~450 m cell over every road network of a tile (all scenery packs together), for the
// built-up test. Waterways and power lines are not counted.
struct BuiltMap {
    float at(double lat, double lon) const;
    void add(double lat, double lon, float km);
private:
    struct Square { uint64_t key = ~0ull; float km = 0; };
    size_t find(uint64_t key) const;  // where it is, or belongs
    std::vector<Square> squares_;     // a power of two, at most half full
    size_t used_ = 0;
};
BuiltMap built_map(const std::vector<scen::TileNetworks>& nets);
// `keep(lat, lon)` filters lamps (e.g. by radius). Appends to `out`. `head_of` gives the model's light
// position for a rule (or !ok: a typical height is used, at the pole). `built`: the tile's built-up map over
// all its networks (built from `tn` alone if null).
void place_lamps(const scen::TileNetworks& tn, const std::function<bool(double, double)>& keep, std::vector<RoadLamp>& out, PlaceStats& st,
                 const std::function<LampHead(const scen::LampRule&)>& head_of = nullptr, const PlaceOptions& opt = {}, const BuiltMap* built = nullptr);


// Where lights never go: open water (from the base mesh) and airport ground (from apt.dat).
constexpr int kMaskN = 512;               // mask cells per tile side (~220 m)
constexpr double kDeepWaterM = 1000.0;    // water this far from land is open water: bridges near shore keep their lamps
struct TileMasks {
    scen::WaterMask water;          // empty: unknown (all land)
    std::vector<uint8_t> airport;   // kMaskN x kMaskN, 1 = airport ground; empty: none
    bool no_base_mesh = false;      // no base mesh covers this tile at all: open ocean
};
struct FilterStats { size_t water = 0, airport = 0; };
// Drops lights in out[from..] on open water or airport ground; houses and car parks also on any water.
FilterStats filter_lamps(std::vector<RoadLamp>& out, size_t from, int lat, int lon, const TileMasks& m);

// User's "off near these airports" zones: circles around airport centres.
struct OffZone { double lat, lon, r_m; };
// Drops lights in out[from..] inside any zone. Returns how many.
size_t filter_zones(std::vector<RoadLamp>& out, size_t from, const std::vector<OffZone>& zones);

}  // namespace lg::lamps
