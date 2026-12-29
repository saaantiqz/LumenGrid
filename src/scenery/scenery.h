// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Works out which road networks X-Plane really draws for a 1x1 degree tile on this machine:
// scenery_packs.ini priority, overlay vs base mesh, sim/exclude_net, and library.txt
// resolution of the .net file (with REGION_RECT / REGION_ALL and a traffic-side rule for the
// common left/right-traffic region bitmaps). Read-only: never writes anything in the X-Plane folder.
#include "scenery/dsf.h"
#include "scenery/netdef.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace lg::scen {

// Absolute pack folders (with trailing '/'), highest priority first, Global Scenery last.
std::vector<std::string> scenery_pack_order(const std::string& xp_root);

bool is_left_traffic(double lat, double lon);

class Library {
public:
    void load(const std::vector<std::string>& packs, const std::string& xp_root);
    // Absolute path of the file that X-Plane uses for virtual path `vpath` at lat/lon, or "".
    std::string resolve(const std::string& vpath, double lat, double lon) const;
    size_t size() const { return count_; }  // all of them, also those of kinds nobody here asks for (only counted)

private:
    struct Region { enum { ALL, RECT, LEFT_TRAFFIC, RIGHT_TRAFFIC, UNKNOWN } kind = ALL; Rect r{}; };
    struct Entry { uint32_t text; uint32_t dir, region; int pack; uint32_t next; };  // next: with the same hash, or kNone
    static constexpr uint32_t kNone = 0xffffffffu;
    size_t count_ = 0;
    std::vector<Entry> entries_;     // in priority order
    std::string text_;               // of each entry: virtual path, 0, file within its pack, 0
    std::vector<std::string> dirs_;  // the packs
    std::vector<Region> regions_;
    std::vector<uint32_t> first_;    // by hash of the virtual path (a power of two): the first entry
};

// Road chains from one source DSF, with the road-type table for each of its .net definitions.
struct TileNetworks {
    std::string dsf_path;
    DsfNet dsf;
    std::vector<std::shared_ptr<NetDef>> defs;  // parallel to dsf.net_defs (null if unresolved)
    std::vector<std::string> def_paths;
};

struct TileReport {
    std::vector<std::string> lines;  // human-readable decisions, for the log
};

// The base-mesh DSF X-Plane uses for tile (lat_s, lon_w): the first non-overlay one by priority, or "".
std::string base_mesh_path(int lat_s, int lon_w, const std::vector<std::string>& packs);

// All road networks X-Plane would draw in tile (lat_s, lon_w). Chains inside an exclusion of a
// higher-priority pack are removed. `net_cache` avoids re-parsing the same .net file.
std::vector<TileNetworks> gather_tile_networks(int lat_s, int lon_w, const std::vector<std::string>& packs, const Library& lib,
                                               std::vector<std::pair<std::string, std::shared_ptr<NetDef>>>& net_cache, TileReport& rep, Unpacked* keep = nullptr);

}  // namespace lg::scen
