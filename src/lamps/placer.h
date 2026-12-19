// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Turns road chains + .net lamp rules into individual street lamps (lat/lon + attributes).
// Deterministic: the same scenery always gives the same lamps (seeded hashes, no global RNG).
#include "scenery/scenery.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace lg::lamps {

struct RoadLamp {
    double lat, lon;
    float head_m;      // lamp head height above ground
    uint8_t kind;      // scen::LampKind
    uint8_t color;     // 0 HPS, 1 LED 3000 K, 2 LED 4000 K, 3 LED cool 5000-5700 K
    uint8_t level;     // 0..3 brightness variant
    uint8_t far_only;  // 1 = not drawn in the nearest band (X-Plane draws its own cars and buildings up close)
};
// Light kinds beyond scen::LampKind (street lamps 0-2): far traffic and roadside commercial lighting.
// Also: house and window light in built-up areas, and high-mast lighting at motorway junctions.
constexpr uint8_t kKindHeadlights = 3, kKindTaillights = 4, kKindLot = 5, kKindHouse = 6, kKindMast = 7, kNumKinds = 8;

struct PlaceStats { size_t chains = 0, chains_with_rules = 0, candidates = 0, lamps = 0; double road_km = 0; };

// Smooth multi-octave noise in [0,1], equalised so that a band [lo,hi) is chosen with probability
// hi - lo, like X-Plane's OBJECT_FREQ bands are meant to be.
float freq_noise(double x_m, double y_m, const float prd[4], const float amp[4]);

// Share of each lamp technology in a region (2026 estimate from published conversion programmes:
// docs/01-research-spike.md section 3). Residential: HPS, LED 3000 K, cool LED 5000-5700 K, rest LED 4000 K. Highways: HPS, rest LED 4000 K.
struct RegionMix { float res_hps, res_3000, res_cool, hwy_hps; const char* name; };  // rest of LED: 4000 K
RegionMix region_mix(double lat, double lon);
// Late-night practice (about 00:30-05:00 local): share of small-street lamps switched off (part-night lighting,
// common in French communes and parts of Germany and the UK) and share of LED lamps dimmed (UK councils,
// northern Europe). Rough 2026 estimates.
struct NightPolicy { float off, dim; };
NightPolicy night_policy(double lat, double lon);

// Where a lamp model's light sits, in the model's own frame (x right, y up, -z forward), as X-Plane's
// street lamp OBJs give it: e.g. the cantilever lamps at 7.56 m up, 2.64 m out on the arm.
struct LampHead { float x = 0, y = 0, z = 0; bool ok = false; };
// Reads the first LIGHT_NAMED / LIGHT_PARAM / LIGHT_CUSTOM position from an OBJ file.
LampHead read_lamp_head(const std::string& obj_path);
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
// `keep(lat, lon)` filters lamps (e.g. by radius). Appends to `out`. `head_of` gives the model's light
// position for a rule (or !ok: a typical height is used, at the pole).
void place_lamps(const scen::TileNetworks& tn, const std::function<bool(double, double)>& keep, std::vector<RoadLamp>& out, PlaceStats& st,
                 const std::function<LampHead(const scen::LampRule&)>& head_of = nullptr, const PlaceOptions& opt = {});

}  // namespace lg::lamps
