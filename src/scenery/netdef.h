// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Reads the street-lamp rules out of an X-Plane road network (.net) file.
// Written from Laminar's public "Vector Network (.net) File Format Specification".
//  VROAD / ROAD_DRAPED <mode> <virtual type> ... + ROAD_DRAPE_CHOICE <max AGL> <real type>: what a DSF subtype means.
//  ROAD_TYPE <id> <width> ...; ROAD_CENTER <m from left edge>.
//  OBJECT_DRAPED|OBJECT_GRADED DIST <obj> dx1 dx2 a1 a2 dist1 dist2 off1 off2 [lo hi]
//  OBJECT_FREQ lo hi prd1 amp1 .. prd4 amp4  (fractal noise acceptance band for the previous object)
// Only objects under lib/g10/streetlights/ are kept. No X-Plane dependency.
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace lg::scen {

enum LampKind : uint8_t { LAMP_RESIDENTIAL = 0, LAMP_PRIMARY = 1, LAMP_HIGHWAY = 2 };

struct LampRule {
    LampKind kind;
    float lateral;          // metres right of the road centreline (+ = right of travel direction)
    float dist_min, dist_max;
    float off_start, off_end;
    float freq_lo = 0, freq_hi = 1;
    float prd[4] = {}, amp[4] = {};
    float angle = 0;                 // clockwise rotation of the model from facing along the road (deg)
    std::string obj;                 // library path of the model, and OBJECT_ALT alternatives
    std::vector<std::string> alts;
};

struct RoadType {
    float width = 0, center = 0;
    bool cars = false;               // has CAR_DRAPED/CAR_GRADED lanes: a real road, not a railway or power line
    uint8_t lanes = 0;               // number of CAR lanes (both directions): 4+ main road, 6+ motorway
    bool waterway = false;           // its "cars" are ships or boats (simHeaven's ship routes): water, never lit
    std::vector<LampRule> lamps;
};

struct NetDef {
    std::unordered_map<uint32_t, RoadType> types;
    std::unordered_map<uint32_t, std::vector<uint32_t>> drape_choices;  // virtual type -> real types at ground level
    size_t lamp_rules = 0;
    size_t waterways = 0;  // road types whose vehicles are all boats
    // Real road type for a DSF subtype (virtual types resolve to their first ground-level choice).
    const RoadType* resolve(uint32_t subtype) const;
};

bool parse_net(const std::string& text, NetDef& out);
bool parse_net_file(const std::string& path, NetDef& out);
LampKind lamp_kind_for(const std::string& obj_path);
// True for a vehicle model that is a ship or boat (by its path: ship, boat, ferry, yacht, ...).
bool is_boat_model(const std::string& obj_path);

}  // namespace lg::scen
