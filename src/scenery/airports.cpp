// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "scenery/airports.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lg::scen {

namespace {
constexpr double kDeg = 3.14159265358979 / 180.0;

// Splits a line into fields (in place, no allocation beyond the vector).
int fields(const char* p, const char* end, const char** f, int maxf) {
    int n = 0;
    while (p < end && n < maxf) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) ++p;
        if (p >= end) break;
        f[n++] = p;
        while (p < end && *p != ' ' && *p != '\t' && *p != '\r') ++p;
    }
    return n;
}
double fnum(const char* s) { return std::strtod(s, nullptr); }
}  // namespace

void AirportIndex::add_text(const std::string& text, std::unordered_map<std::string, bool>& seen) {
    const char* p = text.data();
    const char* end = p + text.size();
    bool skip = true;  // inside an airport we don't take
    std::vector<LL> ring;
    bool in_boundary = false, ring_done = false;
    std::string cur;    // ICAO of the airport being read
    int center_q = 0;   // quality of its centre so far: 0 none, 1 boundary, 2 runway, 3 datum
    double dlat = 1e9;  // row 1302 datum_lat, waiting for datum_lon
    auto set_center = [&](double lat, double lon, int q) {
        if (cur.empty() || q <= center_q || !std::isfinite(lat) || !std::isfinite(lon) || std::fabs(lat) > 90 || std::fabs(lon) > 180) return;
        if (lat == 0 && lon == 0) return;
        centers[cur] = LL{lon, lat};
        center_q = q;
    };
    auto finish = [&](std::vector<LL> pts) {
        if (pts.size() < 3) return;
        Poly q{std::move(pts), 1e9, 1e9, -1e9, -1e9};
        for (auto& v : q.pts) { q.w = std::min(q.w, v.lon); q.e = std::max(q.e, v.lon); q.s = std::min(q.s, v.lat); q.n = std::max(q.n, v.lat); }
        if (q.e - q.w > 0.5 || q.n - q.s > 0.5) return;  // broken data: no airport is 50 km across
        set_center(0.5 * (q.s + q.n), 0.5 * (q.w + q.e), 1);
        uint32_t id = (uint32_t)polys.size();
        for (int la = (int)std::floor(q.s); la <= (int)std::floor(q.n); ++la)
            for (int lo = (int)std::floor(q.w); lo <= (int)std::floor(q.e); ++lo) by_tile[key(la, lo)].push_back(id);
        polys.push_back(std::move(q));
    };
    const char* f[32];
    while (p < end) {
        const char* nl = (const char*)std::memchr(p, '\n', size_t(end - p));
        const char* le = nl ? nl : end;
        // Cheap row-code test first: only a few row types matter.
        const char c0 = *p;
        if (c0 == '1') {
            int n = fields(p, le, f, 32);
            int code = n ? std::atoi(f[0]) : 0;
            if (code == 1 || code == 16 || code == 17) {
                if (in_boundary && !ring_done && ring.size() >= 3) finish(ring);
                in_boundary = false;
                ring.clear();
                skip = true;
                cur.clear();
                center_q = 0;
                dlat = 1e9;
                if (n >= 5) {
                    std::string icao(f[4], (size_t)(std::strcspn(f[4], " \t\r\n")));
                    if (!seen.count(icao)) { seen[icao] = true; skip = false; ++airports; cur = icao; }
                }
            } else if (!skip && code == 1302 && n >= 3) {
                const size_t kl = std::strcspn(f[1], " \t\r\n");
                std::string k(f[1], kl);
                if (k == "datum_lat") dlat = fnum(f[2]);
                else if (k == "datum_lon" && dlat < 1e8) { set_center(dlat, fnum(f[2]), 3); dlat = 1e9; }
            } else if (!skip && code == 100 && n >= 20) {
                double la1 = fnum(f[9]), lo1 = fnum(f[10]), la2 = fnum(f[18]), lo2 = fnum(f[19]), width = fnum(f[1]);
                double kx = 111320.0 * std::cos(0.5 * (la1 + la2) * kDeg), ky = 110574.0;
                double dx = (lo2 - lo1) * kx, dy = (la2 - la1) * ky, len = std::hypot(dx, dy);
                if (len > 50 && len < 8000 && kx > 1000) {
                    set_center(0.5 * (la1 + la2), 0.5 * (lo1 + lo2), 2);
                    double ux = dx / len, uy = dy / len;
                    double half = std::max(120.0, width * 0.5 + 75.0), ext = 150.0;  // runway strip (wider than a mask cell) and the light lanes
                    auto P = [&](double along, double side) {
                        double x = along * ux - side * uy, y = along * uy + side * ux;
                        return LL{lo1 + x / kx, la1 + y / ky};
                    };
                    finish({P(-ext, -half), P(len + ext, -half), P(len + ext, half), P(-ext, half)});
                    ++runways;
                }
            } else if (!skip && code == 130) {
                if (in_boundary && !ring_done && ring.size() >= 3) finish(ring);
                in_boundary = true;
                ring_done = false;
                ring.clear();
                ++boundaries;
            } else if (!skip && in_boundary && !ring_done && code >= 111 && code <= 116 && n >= 3) {
                ring.push_back({fnum(f[2]), fnum(f[1])});
                if (code >= 113) {  // 113/114 close the ring, 115/116 end the line: first ring is the outer edge
                    ring_done = true;
                    finish(ring);
                    ring.clear();
                }
            } else if (in_boundary && (code < 111 || code > 116)) {
                in_boundary = false;
            }
        } else if (in_boundary && c0 != ' ' && c0 != '\r' && c0 != '\n') {
            in_boundary = false;  // any other row ends the boundary
        }
        p = le + 1;
    }
    if (in_boundary && !ring_done && ring.size() >= 3) finish(ring);
}

bool AirportIndex::add_file(const std::string& path, std::unordered_map<std::string, bool>& seen) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    // Read in large blocks, cut at a line end, so a 400 MB file never sits in memory at once.
    std::string buf, carry;
    std::vector<char> block(8 << 20);
    size_t n;
    while ((n = std::fread(block.data(), 1, block.size(), fp)) > 0) {
        buf = std::move(carry);
        buf.append(block.data(), n);
        size_t cut = buf.rfind('\n');
        if (cut == std::string::npos) { carry = std::move(buf); continue; }
        carry.assign(buf, cut + 1, std::string::npos);
        buf.resize(cut + 1);
        add_text(buf, seen);
    }
    if (!carry.empty()) add_text(carry, seen);
    std::fclose(fp);
    return true;
}

void AirportIndex::mask(int lat, int lon, int n, std::vector<uint8_t>& cell) const {
    cell.assign(size_t(n) * n, 0);
    auto it = by_tile.find(key(lat, lon));
    if (it == by_tile.end()) return;
    std::vector<double> xs;
    for (uint32_t id : it->second) {
        const Poly& q = polys[id];
        int j0 = std::max(0, (int)std::floor((q.s - lat) * n)), j1 = std::min(n - 1, (int)std::floor((q.n - lat) * n));
        for (int j = j0; j <= j1; ++j) {
            double y = lat + (j + 0.5) / n;
            xs.clear();
            for (size_t a = 0, b = q.pts.size() - 1; a < q.pts.size(); b = a++) {
                const LL &A = q.pts[a], &B = q.pts[b];
                if ((A.lat > y) != (B.lat > y)) xs.push_back(A.lon + (y - A.lat) / (B.lat - A.lat) * (B.lon - A.lon));
            }
            std::sort(xs.begin(), xs.end());
            for (size_t k = 0; k + 1 < xs.size(); k += 2) {
                int i0 = std::max(0, (int)std::ceil((xs[k] - lon) * n - 0.5)), i1 = std::min(n - 1, (int)std::floor((xs[k + 1] - lon) * n - 0.5));
                for (int i = i0; i <= i1; ++i) cell[size_t(j) * n + i] = 1;
            }
        }
    }
}

std::vector<std::string> apt_dat_files(const std::vector<std::string>& packs, const std::string& xp_root) {
    std::vector<std::string> out;
    for (const auto& pk : packs) {
        std::string f = pk + "Earth nav data/apt.dat";
        if (FILE* fp = std::fopen(f.c_str(), "rb")) { std::fclose(fp); out.push_back(f); }
    }
    bool have_global = false;
    for (const auto& f : out) have_global |= f.find("Global Airports") != std::string::npos;
    std::string g = xp_root + (xp_root.empty() || xp_root.back() == '/' || xp_root.back() == '\\' ? "" : "/") +
                    "Global Scenery/Global Airports/Earth nav data/apt.dat";
    if (!have_global)
        if (FILE* fp = std::fopen(g.c_str(), "rb")) { std::fclose(fp); out.push_back(g); }
    return out;
}

}  // namespace lg::scen
