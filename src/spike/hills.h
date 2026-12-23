// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Which pieces of the city are behind the ground, seen from the camera (docs/07-optimization.md section 3). On a runway
// that is most of them, and X-Plane still works through every light of a piece nobody can see. When in doubt a piece is in sight:
// ground heights are the lowest of their square, lamps count as higher and the camera as higher than they are.
// No X-Plane dependency.
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace lg::spike {

// Ground of a 1 x 1 degree tile: the lowest height in each of kN x kN squares (metres; rows from the south, columns from the west).
struct HillTile {
    static constexpr int kN = 400;  // squares of about 280 x 230 m
    std::vector<int16_t> low;       // empty: nothing known, hides nothing
};
constexpr int16_t kNoGround = -32000;
// From the ground's triangles (scen::GroundMesh: degrees east and north of the tile's corner, metres; three corners each).
std::shared_ptr<const HillTile> hill_tile(const std::vector<float>& v, const std::vector<uint32_t>& tri);

class Skyline {
public:
    using Tiles = std::map<std::pair<int, int>, std::shared_ptr<const HillTile>>;  // by south-west corner (lat, lon)
    // What the ground hides from an eye here, out to far_m. About 13 ms: for a worker.
    void look(const Tiles& tiles, double lat, double lon, double h, double far_m);
    // Whether all of a box is behind the ground: its edges in degrees, the height of its highest lamp, with `spare` metres more.
    bool hides(double south, double west, double north, double east, double top, double spare) const;
private:
    static constexpr int kDirs = 1440;
    double lat_ = 0, lon_ = 0, h_ = 0;
    std::vector<float> r_, rise_;  // distances; for each direction the steepest line of sight that still meets ground before that distance
    void place(double lat, double lon, double& x, double& y) const;
};

}  // namespace lg::spike
