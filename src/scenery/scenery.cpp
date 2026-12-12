// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "scenery/scenery.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace lg::scen {
namespace {

std::string slashes(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}
std::string with_slash(std::string s) {
    s = slashes(s);
    if (!s.empty() && s.back() != '/') s += '/';
    return s;
}
std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
bool exists(const std::string& p) {
    std::error_code ec;
    return fs::exists(fs::u8path(p), ec);
}

}  // namespace

std::vector<std::string> scenery_pack_order(const std::string& xp_root_in) {
    std::string root = with_slash(xp_root_in);
    std::vector<std::string> out;
    std::ifstream ini(fs::u8path(root + "Custom Scenery/scenery_packs.ini"));
    for (std::string line; std::getline(ini, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string key = "SCENERY_PACK ";
        if (line.rfind(key, 0) != 0) continue;  // SCENERY_PACK_DISABLED and others are skipped
        std::string p = line.substr(key.size());
        if (p.empty() || p[0] == '*') continue;  // *GLOBAL_AIRPORTS* token: no roads
        p = with_slash(p);
        bool absolute = p.size() > 1 && (p[1] == ':' || p[0] == '/');
        out.push_back(absolute ? p : root + p);
    }
    std::error_code ec;
    std::vector<std::string> global;
    for (auto& d : fs::directory_iterator(fs::u8path(root + "Global Scenery"), ec))
        if (d.is_directory()) global.push_back(with_slash(d.path().u8string()));
    std::sort(global.begin(), global.end());
    out.insert(out.end(), global.begin(), global.end());
    return out;
}

bool is_left_traffic(double lat, double lon) {
    struct Box { double s, w, n, e; };
    static const Box boxes[] = {
        {49.8, -10.8, 61.0, 1.9},    // UK and Ireland
        {24.0, 122.8, 46.0, 146.0},  // Japan
        {-48.0, 112.0, -9.0, 180.0}, // Australia, New Zealand
        {5.5, 60.0, 37.0, 92.5},     // India, Pakistan, Sri Lanka, Bangladesh, Nepal
        {-35.0, 10.0, -8.0, 41.0},   // Southern and East Africa (approx.)
        {-11.0, 95.0, 7.5, 141.0},   // Indonesia, Malaysia, Singapore
        {5.5, 97.3, 20.5, 106.0},    // Thailand
        {22.1, 113.8, 22.6, 114.5},  // Hong Kong
    };
    for (auto& b : boxes)
        if (lat >= b.s && lat <= b.n && lon >= b.w && lon <= b.e) return true;
    return false;
}

void Library::load(const std::vector<std::string>& packs, const std::string& xp_root_in) {
    entries_.clear();
    std::vector<std::string> dirs = packs;
    std::string root = with_slash(xp_root_in);
    std::error_code ec;
    std::vector<std::string> defaults;
    for (auto& d : fs::directory_iterator(fs::u8path(root + "Resources/default scenery"), ec))
        if (d.is_directory()) defaults.push_back(with_slash(d.path().u8string()));
    std::sort(defaults.begin(), defaults.end());
    dirs.insert(dirs.end(), defaults.begin(), defaults.end());

    for (int pi = 0; pi < (int)dirs.size(); ++pi) {
        std::ifstream f(fs::u8path(dirs[pi] + "library.txt"));
        if (!f) continue;
        std::map<std::string, Region> defs;
        std::string defining;
        Region cur;  // each library starts with REGION_ALL
        for (std::string line; std::getline(f, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::istringstream ls(line);
            std::string k;
            if (!(ls >> k) || k[0] == '#') continue;
            if (k == "REGION_DEFINE") { ls >> defining; defs[defining] = Region{}; }
            else if (k == "REGION_ALL") { if (!defining.empty()) defs[defining].kind = Region::ALL; }
            else if (k == "REGION_RECT") {
                Region r; r.kind = Region::RECT;
                ls >> r.r.west >> r.r.south >> r.r.east >> r.r.north;
                if (!defining.empty()) defs[defining] = r;
            } else if (k == "REGION_BITMAP") {
                std::string bmp; std::getline(ls, bmp);
                std::string n = lower(defining + " " + bmp);
                Region r;
                bool traffic = n.find("traffic") != std::string::npos;
                r.kind = traffic && n.find("left") != std::string::npos ? Region::LEFT_TRAFFIC
                         : traffic && n.find("right") != std::string::npos ? Region::RIGHT_TRAFFIC
                                                                           : Region::UNKNOWN;
                if (!defining.empty()) defs[defining] = r;
            } else if (k == "REGION") {
                std::string name; ls >> name;
                auto it = defs.find(name);
                cur = it != defs.end() ? it->second : Region{Region::UNKNOWN, {}};
            } else if (k == "EXPORT" || k == "EXPORT_EXCLUDE" || k == "EXPORT_EXTEND" || k == "EXPORT_BACKUP" || k == "EXPORT_RATIO") {
                if (k == "EXPORT_RATIO") { double ratio; ls >> ratio; }
                std::string v, rest;
                ls >> v;
                std::getline(ls, rest);
                size_t a = rest.find_first_not_of(" \t");
                if (v.empty() || a == std::string::npos) continue;
                rest = rest.substr(a);
                while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t')) rest.pop_back();
                entries_.push_back({slashes(v), dirs[pi] + slashes(rest), k == "EXPORT_BACKUP" ? pi + 100000 : pi, cur});
            }
        }
    }
    std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) { return a.pack < b.pack; });
}

std::string Library::resolve(const std::string& vpath_in, double lat, double lon) const {
    std::string v = slashes(vpath_in);
    for (const Entry& e : entries_) {
        if (e.vpath != v) continue;
        bool ok = false;
        switch (e.region.kind) {
            case Region::ALL: ok = true; break;
            case Region::RECT: ok = e.region.r.contains(lon, lat); break;
            case Region::LEFT_TRAFFIC: ok = is_left_traffic(lat, lon); break;
            case Region::RIGHT_TRAFFIC: ok = !is_left_traffic(lat, lon); break;
            case Region::UNKNOWN: ok = false; break;
        }
        if (ok && exists(e.file)) return e.file;
    }
    return {};
}

std::string base_mesh_path(int lat_s, int lon_w, const std::vector<std::string>& packs) {
    char folder[16], name[16];
    int lat10 = (int)std::floor(lat_s / 10.0) * 10, lon10 = (int)std::floor(lon_w / 10.0) * 10;
    std::snprintf(folder, sizeof folder, "%+03d%+04d", lat10, lon10);
    std::snprintf(name, sizeof name, "%+03d%+04d", lat_s, lon_w);
    for (const std::string& pack : packs) {
        std::string path = pack + "Earth nav data/" + folder + "/" + name + ".dsf";
        if (!exists(path)) continue;
        DsfNet head;
        std::string err;
        if (read_dsf_header_file(path, head, err) && !head.overlay) return path;
    }
    return "";
}

std::vector<TileNetworks> gather_tile_networks(int lat_s, int lon_w, const std::vector<std::string>& packs, const Library& lib,
                                               std::vector<std::pair<std::string, std::shared_ptr<NetDef>>>& net_cache, TileReport& rep) {
    char folder[16], name[16];
    int lat10 = (int)std::floor(lat_s / 10.0) * 10, lon10 = (int)std::floor(lon_w / 10.0) * 10;
    std::snprintf(folder, sizeof folder, "%+03d%+04d", lat10, lon10);
    std::snprintf(name, sizeof name, "%+03d%+04d", lat_s, lon_w);
    const double clat = lat_s + 0.5, clon = lon_w + 0.5;

    std::vector<TileNetworks> out;
    std::vector<Rect> excluded;  // from higher-priority packs
    bool have_base = false;
    char buf[1024];
    for (const std::string& pack : packs) {
        std::string path = pack + "Earth nav data/" + folder + "/" + name + ".dsf";
        if (!exists(path)) continue;
        DsfNet head;
        std::string err;
        if (!read_dsf_header_file(path, head, err)) {
            std::snprintf(buf, sizeof buf, "%s: unreadable (%s), skipped", path.c_str(), err.c_str());
            rep.lines.push_back(buf);
            continue;
        }
        bool use = head.overlay || !have_base;
        if (!head.overlay) have_base = true;

        if (use) {
            TileNetworks tn;
            tn.dsf_path = path;
            if (!read_dsf_file(path, tn.dsf, err)) {
                std::snprintf(buf, sizeof buf, "%s: read error (%s), skipped", path.c_str(), err.c_str());
                rep.lines.push_back(buf);
            } else if (!tn.dsf.chains.empty()) {
                size_t removed = 0;
                for (Chain& c : tn.dsf.chains) {
                    const LL& p = tn.dsf.pts[c.first];
                    for (const Rect& r : excluded)
                        if (r.contains(p.lon, p.lat)) { c.count = 0; ++removed; break; }
                }
                size_t lamp_rules = 0;
                for (const std::string& d : tn.dsf.net_defs) {
                    std::string file = lib.resolve(d, clat, clon);
                    if (file.empty() && exists(pack + d)) file = pack + d;
                    std::shared_ptr<NetDef> nd;
                    for (auto& [p, def] : net_cache)
                        if (p == file) nd = def;
                    if (!nd && !file.empty()) {
                        nd = std::make_shared<NetDef>();
                        if (!parse_net_file(file, *nd)) nd.reset();
                        net_cache.push_back({file, nd});
                    }
                    if (nd) lamp_rules += nd->lamp_rules;
                    tn.defs.push_back(nd);
                    tn.def_paths.push_back(file.empty() ? "(unresolved) " + d : file);
                }
                std::snprintf(buf, sizeof buf, "%s: %s, %zu road chains (%zu removed by exclusions above it), nets: %s (%zu lamp rules)", path.c_str(),
                              head.overlay ? "overlay" : "base mesh", tn.dsf.chains.size(), removed,
                              tn.def_paths.empty() ? "-" : tn.def_paths[0].c_str(), lamp_rules);
                rep.lines.push_back(buf);
                out.push_back(std::move(tn));
            }
        }
        if (head.overlay)
            for (const Rect& r : head.exclude_net) excluded.push_back(r);
    }
    return out;
}

}  // namespace lg::scen
