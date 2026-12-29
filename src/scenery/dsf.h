// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Reader for X-Plane DSF files: header properties and road-network chains only.
// Written from Laminar Research's public DSF specification. No X-Plane dependency.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lg::scen {

struct LL { double lon, lat; };

struct Rect {
    double west, south, east, north;
    bool contains(double lon, double lat) const { return lon >= west && lon <= east && lat >= south && lat <= north; }
};

// One network chain: junction to junction. Points live in DsfNet::pts[first .. first+count).
struct Chain {
    uint32_t def;      // index into DsfNet::net_defs (which .net file)
    uint32_t subtype;  // road (virtual) type inside that .net file
    uint32_t first, count;
};

struct DsfNet {
    bool overlay = false;
    bool compressed = false;  // 7-Zip wrapped (X-Plane's global scenery); not read here
    std::vector<Rect> exclude_net;
    std::vector<std::string> net_defs;
    std::vector<LL> pts;
    std::vector<Chain> chains;
    size_t chains_ending_on_junction = 0;  // sanity statistic
};

// Coarse terrain elevation of one 1x1 degree tile, n x n cells (cell means of mesh vertices).
struct ElevGrid {
    int n = 0;
    double lat_s = 0, lon_w = 0;
    std::vector<float> h;  // row-major: row = latitude cell, col = longitude cell
    size_t samples = 0;
    bool ok() const { return n > 0 && samples > 0; }
    // Bilinear between cell centres; 0 when the grid is empty.
    float at(double lat, double lon) const;
};

// Accumulates (lon, lat, elevation) samples; finish() fills empty cells from the nearest coarser
// level that has data (n, n/2, ..., 1), so every cell gets a value once any sample exists.
class ElevAccum {
public:
    ElevAccum(int lat_s, int lon_w, int n);
    void add(double lon, double lat, double elev_m);
    ElevGrid finish() const;

private:
    int lat_s_, lon_w_, n_;
    std::vector<double> sum_;
    std::vector<uint32_t> cnt_;
    size_t samples_ = 0;
};

// Open water of one tile from its base mesh: cells whose centre lies in a triangle of X-Plane's water terrain
// (terrain_Water), and "deep" cells: water further than `deep_m` from any land cell (open sea, wide lakes).
// Lamps are never placed on deep water; bridges near the shore keep theirs.
struct WaterMask {
    int n = 0;
    double lat_s = 0, lon_w = 0;
    std::vector<uint8_t> cell;  // 0 land, 1 water near land, 2 deep water
    size_t water_tris = 0;
    bool ok() const { return n > 0; }
    uint8_t at(double lat, double lon) const;
    double water_share() const;
};

// The ground of one tile as X-Plane draws it: the triangles of its base mesh.
struct GroundMesh {
    std::vector<float> v;       // three per corner: degrees east and north of the tile's corner, metres above sea level
    std::vector<uint32_t> tri;  // three corners each
    // Height under each point; NaN where there is no ground (or none with a height of its own). Any order; 1.4 million
    // triangles and 1 million points take about a third of a second.
    void heights(int lat_s, int lon_w, const std::vector<LL>& at, std::vector<float>& out) const;
};

// Terrain elevation from a base-mesh DSF: its 16-bit terrain point pools (POOL/SCAL with >= 5 planes:
// lon, lat, elevation, normal...). Vertices with the "take from raster" marker (-32768) are skipped.
// A 7-Zip compressed file yields an empty grid (not an error).
bool read_dsf_elevation_file(const std::string& path, int lat_s, int lon_w, int n, ElevGrid& out, std::string& err);
bool read_dsf_elevation_mem(const uint8_t* data, size_t size, int lat_s, int lon_w, int n, ElevGrid& out, std::string& err);
// A packed file as unpacked for its roads, so that its ground can be read without unpacking it again (over a second in a city).
struct Unpacked { std::string path; std::vector<uint8_t> bytes; };
// Elevation, water and the ground's triangles in one pass over the base mesh. water_n = 0: no water mask. Takes (and empties) `keep`
// if it holds this file.
bool read_dsf_terrain_file(const std::string& path, int lat_s, int lon_w, int n, ElevGrid& elev, int water_n, double deep_m, WaterMask& water,
                           std::string& err, GroundMesh* mesh = nullptr, Unpacked* keep = nullptr);
bool read_dsf_terrain_mem(const uint8_t* data, size_t size, int lat_s, int lon_w, int n, ElevGrid& elev, int water_n, double deep_m, WaterMask& water,
                          std::string& err, GroundMesh* mesh = nullptr);

bool read_dsf_mem(const uint8_t* data, size_t size, DsfNet& out, std::string& err);
// The road network. Of a file without one only the start is read. A packed file's bytes go into `keep`.
bool read_dsf_file(const std::string& path, DsfNet& out, std::string& err, Unpacked* keep = nullptr);
// Reads only the header atom (overlay flag, exclusions) without decoding geometry.
bool read_dsf_header_file(const std::string& path, DsfNet& out, std::string& err);

}  // namespace lg::scen
