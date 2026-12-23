// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Puts a tile's road pieces together into whole streets, and works out what stays visible of them from far away.
// Road files hold short pieces (junction to junction, ~70 m in a town). Dropping lamps piece by piece turns
// streets into scattered dots; dropping them along whole streets keeps every street a line, and dropping whole
// streets, the least important first, keeps the pattern of the city.
#include "scenery/scenery.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace lg::lamps {

struct RoadLamp;

// Distances between streets are kept in one byte: 20 m x 2^(v / 24), up to ~31 km.
inline uint8_t gap_code(double m) { return (uint8_t)std::lround(std::fmin(255.0, std::fmax(0.0, 24.0 * std::log2(std::fmax(m, 1.0) / 20.0)))); }
inline float gap_m(uint8_t v) { return 20.0f * std::exp2(v / 24.0f); }

// Lamps along a street are numbered so that taking every 2nd, 4th, 8th... one is always a part of the fuller set:
// a lamp with step k is still there when lamps are kLampStepM x 2^(k-1) apart (0: it goes first of all).
constexpr float kLampStepM = 25.0f;
constexpr int kMaxLampStep = 12;

struct StreetPart {
    uint32_t street = 0;    // which street this road piece belongs to
    float from = 0;         // where the piece starts along the street, metres
    bool backwards = false; // the piece runs against the street's direction
    uint8_t gap = 0;        // distance between streets here if only those at least as important are counted (gap_code)
    uint8_t block = 0;      // distance between all streets here
};
struct Streets {
    std::vector<StreetPart> part;  // one per chain of the network
    std::vector<float> length;     // of each street, metres
    float along(size_t chain, double s, double chain_len) const {
        const StreetPart& p = part[chain];
        return p.from + (float)(p.backwards ? chain_len - s : s);
    }
};
// Joins pieces that go straight on through a junction (same class of road), then ranks the streets: motorways,
// main roads, side streets, and longer before shorter.
Streets find_streets(const scen::TileNetworks& tn);

// Where a lamp is along its street: one per lamp, same order as the lamps.
struct LampSpot { uint32_t street; float pos; };
// Fills RoadLamp::step of out[from..]. Street lamps are taken by their place along the street, everything else
// (cars, houses, car parks) by chance in the same proportions.
void number_lamps(std::vector<RoadLamp>& out, size_t from, const std::vector<LampSpot>& spots, size_t streets);

}  // namespace lg::lamps
