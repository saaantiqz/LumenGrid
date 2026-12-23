// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Disk cache of placed lamps (1.2): a tile's lamps with their ground heights, so a second flight over the same
// area skips reading the scenery (1-2 s per tile) and the terrain probes on X-Plane's main thread.
// A file is used only when its key matches exactly (LumenGrid version, placement settings, scenery order,
// library.txt files, apt.dat files, the tile's DSF files) and every file the lamps were read from (road
// definitions, lamp models) still has the same size and time. Anything else: read the scenery again.
#include "lamps/placer.h"
#include "spike/hills.h"

#include <cstdint>
#include <string>
#include <vector>

namespace lg::spike {

constexpr uint64_t kCacheMaxBytes = 1536ull << 20;  // 1.5 GB; the least recently used files go first

struct CachedTile {
    std::vector<lamps::RoadLamp> lamps;
    std::vector<float> ground;  // ground height under each lamp (m)
    double road_km = 0;
    std::vector<std::string> deps;  // files the lamps were read from (checked by size and time when loading)
    std::shared_ptr<const HillTile> hills;
};

uint64_t fnv1a(const std::string& s, uint64_t h = 1469598103934665603ull);
// "path|size|time" (or "path|-" when missing): changes whenever the file does.
std::string file_sig(const std::string& path);
// File name for a tile and key: "+50+008_<hash of key>.lgc".
std::string cache_file_name(int lat, int lon, const std::string& key);
// Positions are stored to ~1 cm, heights and the rest exactly.
bool cache_save(const std::string& path, const std::string& key, int lat, int lon, const std::vector<lamps::RoadLamp>& lamps,
                const std::vector<float>& ground, double road_km, const std::vector<std::string>& deps, const HillTile* hills = nullptr);
// False (and why) when the file is missing, broken, for another key, or a file it was read from has changed.
bool cache_load(const std::string& path, const std::string& key, int lat, int lon, CachedTile& t, std::string* why = nullptr);
// Marks a cache file as just used (least recently used files are removed first).
void cache_touch(const std::string& path);
// Deletes the least recently used .lgc files until the folder holds at most 80 % of max_bytes (only when it is
// over max_bytes). Returns the bytes left. With `key_start`, first those whose key starts with something else: another
// version of LumenGrid wrote them, and this one cannot use them.
uint64_t cache_trim(const std::string& dir, uint64_t max_bytes, size_t* removed = nullptr, const std::string& key_start = {});

}  // namespace lg::spike
