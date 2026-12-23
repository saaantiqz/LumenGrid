// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Airport ground from apt.dat (custom airport packs first, then X-Plane's global airports): boundary polygons
// (row 130) and runways (row 100) widened to the runway strip. LumenGrid places no street lights there, so
// aprons and runways keep only X-Plane's and the airport's own lighting. Read-only.
#include "scenery/dsf.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace lg::scen {

struct AirportIndex {
    struct Poly { std::vector<LL> pts; double w, s, e, n; };
    std::unordered_map<int, std::vector<uint32_t>> by_tile;  // tile key -> polygons touching it
    std::vector<Poly> polys;
    size_t airports = 0, runways = 0, boundaries = 0;
    // Airport reference point by ICAO (row 1302 datum, else the first runway's middle, else the boundary's centre).
    std::unordered_map<std::string, LL> centers;

    static int key(int lat, int lon) { return (lat + 90) * 360 + (lon + 180); }
    // Adds one apt.dat. Airports already added (by an earlier, higher-priority file) are skipped.
    bool add_file(const std::string& path, std::unordered_map<std::string, bool>& seen, size_t block_bytes = 8u << 20);
    void add_text(const std::string& text, std::unordered_map<std::string, bool>& seen);
    // Marks airport cells (1) in an n x n grid over tile (lat, lon); cell row j is latitude lat + (j + 0.5) / n.
    void mask(int lat, int lon, int n, std::vector<uint8_t>& cell) const;
    // Parsed index on disk (1.2: parsing every apt.dat took ~1.3 s at each start). load: only for the same key.
    bool save(const std::string& path, const std::string& key) const;
    bool load(const std::string& path, const std::string& key);
};

// apt.dat files X-Plane uses, highest priority first: each pack's Earth nav data/apt.dat, then Global Airports.
std::vector<std::string> apt_dat_files(const std::vector<std::string>& packs, const std::string& xp_root);

}  // namespace lg::scen
