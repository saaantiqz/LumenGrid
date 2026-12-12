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
};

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

// `keep(lat, lon)` filters lamps (e.g. by radius). Appends to `out`.
void place_lamps(const scen::TileNetworks& tn, const std::function<bool(double, double)>& keep, std::vector<RoadLamp>& out, PlaceStats& st);

}  // namespace lg::lamps
