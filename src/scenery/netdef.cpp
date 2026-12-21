// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "scenery/netdef.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace lg::scen {

LampKind lamp_kind_for(const std::string& obj) {
    if (obj.find("Hwy") != std::string::npos || obj.find("Rmp") != std::string::npos || obj.find("Highway") != std::string::npos ||
        obj.find("Ramp") != std::string::npos)
        return LAMP_HIGHWAY;
    if (obj.find("Primary") != std::string::npos) return LAMP_PRIMARY;
    return LAMP_RESIDENTIAL;
}

const RoadType* NetDef::resolve(uint32_t subtype) const {
    auto d = drape_choices.find(subtype);
    if (d != drape_choices.end() && !d->second.empty()) {
        auto t = types.find(d->second.front());
        if (t != types.end()) return &t->second;
    }
    auto t = types.find(subtype);
    return t != types.end() ? &t->second : nullptr;
}

static float num(const std::string& s) { return std::strtof(s.c_str(), nullptr); }

bool is_boat_model(const std::string& obj_path) {
    std::string s = obj_path;
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    for (const char* w : {"ship", "boat", "ferry", "vessel", "yacht", "canoe", "barge", "sailing", "kayak"})
        if (s.find(w) != std::string::npos) return true;
    return false;
}

bool parse_net(const std::string& text, NetDef& out) {
    out = NetDef{};
    std::istringstream in(text);
    std::string line;
    RoadType* cur = nullptr;
    uint32_t cur_virtual = 0;
    bool have_virtual = false;
    bool last_was_lamp = false;
    std::vector<std::string> t;
    std::vector<bool> boat_model;                      // CAR_MODEL list, in order: is it a ship or boat
    std::unordered_map<RoadType*, int> boat_lanes;     // lanes of each type whose vehicle is a boat
    while (std::getline(in, line)) {
        t.clear();
        std::istringstream ls(line);
        for (std::string w; ls >> w;) {
            if (w[0] == '#') break;
            t.push_back(w);
        }
        if (t.empty()) continue;
        const std::string& k = t[0];
        if (k == "ROAD_TYPE" && t.size() >= 3) {
            cur = &out.types[(uint32_t)std::strtoul(t[1].c_str(), nullptr, 10)];
            cur->width = num(t[2]);
            cur->center = cur->width * 0.5f;
            last_was_lamp = false;
        } else if (k == "CAR_MODEL" && t.size() >= 2) {
            boat_model.push_back(is_boat_model(t[1]));
        } else if ((k == "CAR_DRAPED" || k == "CAR_GRADED") && cur) {
            cur->cars = true;
            if (cur->lanes < 255) ++cur->lanes;
            // Last field: index into the CAR_MODEL list.
            size_t mi = t.size() >= 6 ? (size_t)std::strtoul(t.back().c_str(), nullptr, 10) : (size_t)-1;
            if (mi < boat_model.size() && boat_model[mi]) ++boat_lanes[cur];
        } else if (k == "ROAD_CENTER" && t.size() >= 2 && cur) {
            cur->center = num(t[1]);
        } else if (k == "ROAD_DRAPED" && t.size() >= 3) {
            cur_virtual = (uint32_t)std::strtoul(t[2].c_str(), nullptr, 10);
            have_virtual = true;
        } else if (k == "ROAD_DRAPE_CHOICE" && t.size() >= 3 && have_virtual) {
            if (num(t[1]) <= 0.0f) out.drape_choices[cur_virtual].push_back((uint32_t)std::strtoul(t[2].c_str(), nullptr, 10));
        } else if ((k == "OBJECT_DRAPED" || k == "OBJECT_GRADED") && t.size() >= 11 && cur) {
            last_was_lamp = t[1] == "DIST" && t[2].find("/streetlights/") != std::string::npos;
            if (!last_was_lamp) continue;
            LampRule r{};
            r.kind = lamp_kind_for(t[2]);
            r.obj = t[2];
            r.angle = 0.5f * (num(t[5]) + num(t[6]));
            // The X-Plane road files measure lateral position from the road's left edge (see "#left is 0.0,
            // right is <width>" in the files); convert to metres from the centreline.
            r.lateral = 0.5f * (num(t[3]) + num(t[4])) - cur->center;
            r.dist_min = num(t[7]);
            r.dist_max = num(t[8]);
            if (r.dist_min < 5.0f) r.dist_min = 5.0f;  // guard against runaway placement
            if (r.dist_max < r.dist_min) r.dist_max = r.dist_min;
            // Offsets: "start/end" or a single value used at both ends.
            const std::string& o = t[9];
            size_t slash = o.find('/');
            r.off_start = num(o.substr(0, slash));
            r.off_end = slash == std::string::npos ? r.off_start : num(o.substr(slash + 1));
            cur->lamps.push_back(r);
            ++out.lamp_rules;
        } else if (k == "OBJECT_FREQ" && t.size() >= 11 && cur && last_was_lamp && !cur->lamps.empty()) {
            LampRule& r = cur->lamps.back();
            r.freq_lo = num(t[1]);
            r.freq_hi = num(t[2]);
            for (int i = 0; i < 4; ++i) { r.prd[i] = num(t[3 + 2 * i]); r.amp[i] = num(t[4 + 2 * i]); }
        } else if (k == "OBJECT_ALT") {
            // alternative model for the same slot: placement unchanged, head position may differ
            if (last_was_lamp && cur && !cur->lamps.empty() && t.size() >= 2) cur->lamps.back().alts.push_back(t[1]);
        } else if (k.rfind("OBJECT", 0) == 0 || k.rfind("SEGMENT", 0) == 0 || k.rfind("CAR", 0) == 0) {
            last_was_lamp = false;
        }
    }
    // Ship and ferry routes (simHeaven X-World "net2-ships" draws them as a road network with boats for
    // cars): not roads. No lamps, no traffic, no house light along them.
    for (auto& [id, rt] : out.types) {
        auto b = boat_lanes.find(&rt);
        if (b == boat_lanes.end() || b->second < rt.lanes) continue;
        out.lamp_rules -= rt.lamps.size();
        rt.lamps.clear();
        rt.cars = false;
        rt.lanes = 0;
        rt.waterway = true;
        ++out.waterways;
    }
    return !out.types.empty();
}

bool parse_net_file(const std::string& path, NetDef& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string s;
    char buf[1 << 16];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    std::fclose(f);
    return parse_net(s, out);
}

}  // namespace lg::scen
