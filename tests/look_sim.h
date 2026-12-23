// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Shared by the host tools that recreate what the simulator shows: lamps from the plugin's lamp cache, a camera
// like X-Plane's (position, heading, pitch, roll, horizontal field of view) and simple BMP reading.
#include "common/geo.h"
#include "lamps/placer.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace lg::sim {

// A lamp cache file (.lgc, format 2, or 1 from before 1.3: spike/tile_cache.cpp) read without checking its key: for looking at what a
// flight showed, whatever the settings were then.
inline bool load_lgc(const std::string& path, int lat, int lon, std::vector<lamps::RoadLamp>& lamps_out, std::vector<float>& ground) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    struct Closer { FILE* f; ~Closer() { std::fclose(f); } } closer{f};
    auto get = [&](void* p, size_t n) { return std::fread(p, 1, n, f) == n; };
    char magic[4];
    uint32_t fmt = 0, len = 0, nd = 0;
    std::string s;
    if (!get(magic, 4) || std::memcmp(magic, "LGTC", 4) || !get(&fmt, 4) || (fmt != 1 && fmt != 2) || !get(&len, 4) || len > (1u << 20)) return false;
    s.resize(len);
    if (!get(&s[0], len) || !get(&nd, 4) || nd > 100000) return false;
    for (uint32_t i = 0; i < nd; ++i) {
        if (!get(&len, 4) || len > (1u << 16)) return false;
        s.resize(len);
        if (!get(&s[0], len)) return false;
    }
    double road_km = 0;
    uint64_t n = 0;
    if (!get(&road_km, 8) || !get(&n, 8) || n > 50000000ull) return false;
#pragma pack(push, 1)
    struct P { int32_t dlat, dlon; float ground, head; uint8_t kind, color, level, far_road, dir, step, gap, block; };
#pragma pack(pop)
    for (uint64_t i = 0; i < n; ++i) {
        P p{};
        if (!get(&p, fmt == 1 ? 20 : sizeof(P))) return false;
        lamps::RoadLamp l{};
        l.lat = lat + p.dlat * 1e-7;
        l.lon = lon + p.dlon * 1e-7;
        l.head_m = p.head;
        l.kind = p.kind;
        l.color = p.color;
        l.level = p.level;
        l.far_only = p.far_road & 1;
        l.road = (p.far_road >> 1) & 3;
        l.dir = p.dir; l.step = p.step; l.gap = p.gap; l.block = p.block;
        lamps_out.push_back(l);
        ground.push_back(p.ground);
    }
    return true;
}

// X-Plane's world is a plane-tangent frame over the round earth: positions are made relative to a reference point
// (x east, y north, z up, curvature included).
struct Frame {
    geo::Vec3 e, n, u, o;
    explicit Frame(double lat, double lon) { geo::enu_axes(lat, lon, e, n, u); o = geo::to_ecef(lat, lon, 0); }
    geo::Vec3 at(double lat, double lon, double h) const {
        const geo::Vec3 d = geo::to_ecef(lat, lon, h) - o;
        return {d.dot(e), d.dot(n), d.dot(u)};
    }
};

struct Camera {
    double x = 0, y = 0, z = 0;                   // metres in the frame
    double hdg = 0, pitch = 0, roll = 0, fov = 60;  // degrees; fov is horizontal
    int W = 1920, H = 1080;
    geo::Vec3 f, r, u;
    double k = 1;  // pixels per unit tangent
    void set() {
        const double h = hdg * geo::kDeg, p = pitch * geo::kDeg, b = roll * geo::kDeg;
        f = {std::sin(h) * std::cos(p), std::cos(h) * std::cos(p), std::sin(p)};
        const geo::Vec3 r0{std::cos(h), -std::sin(h), 0}, u0{-std::sin(h) * std::sin(p), -std::cos(h) * std::sin(p), std::cos(p)};
        r = {r0.x * std::cos(b) - u0.x * std::sin(b), r0.y * std::cos(b) - u0.y * std::sin(b), r0.z * std::cos(b) - u0.z * std::sin(b)};
        u = {u0.x * std::cos(b) + r0.x * std::sin(b), u0.y * std::cos(b) + r0.y * std::sin(b), u0.z * std::cos(b) + r0.z * std::sin(b)};
        k = 0.5 * W / std::tan(fov * geo::kDeg / 2);
    }
    bool project(double px, double py, double pz, double& sx, double& sy, double& dist) const {
        const double dx = px - x, dy = py - y, dz = pz - z;
        const double zc = dx * f.x + dy * f.y + dz * f.z;
        if (zc < 1) return false;
        sx = 0.5 * W + (dx * r.x + dy * r.y + dz * r.z) / zc * k;
        sy = 0.5 * H - (dx * u.x + dy * u.y + dz * u.z) / zc * k;
        dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        return true;
    }
    // Direction of a pixel, and where it meets the ground (height hz above sea level, earth curvature included).
    bool ground(double sx, double sy, double hz, double& gx, double& gy, double& dist) const {
        const double a = (sx - 0.5 * W) / k, b = (0.5 * H - sy) / k;
        geo::Vec3 d{f.x + a * r.x + b * u.x, f.y + a * r.y + b * u.y, f.z + a * r.z + b * u.z};
        const double L = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), R = 6371000.0;
        d = {d.x / L, d.y / L, d.z / L};
        // |p + t d - centre| = R + hz, centre at (0, 0, -R)
        const double cz = z + R, B = x * d.x + y * d.y + cz * d.z, C = x * x + y * y + cz * cz - (R + hz) * (R + hz), D = B * B - C;
        if (D < 0) return false;
        dist = -B - std::sqrt(D);
        if (dist <= 0) return false;
        gx = x + d.x * dist;
        gy = y + d.y * dist;
        return true;
    }
};

// 24-bit uncompressed BMP, as RGB bytes, top row first.
struct Image { int W = 0, H = 0; std::vector<uint8_t> px; const uint8_t* at(int x, int y) const { return &px[((size_t)y * W + x) * 3]; } };
inline bool load_bmp(const std::string& path, Image& im) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    struct Closer { FILE* f; ~Closer() { std::fclose(f); } } closer{f};
    uint8_t h[54];
    if (std::fread(h, 1, 54, f) != 54 || h[0] != 'B' || h[1] != 'M') return false;
    auto u32 = [&](int o) { return (uint32_t)h[o] | (uint32_t)h[o + 1] << 8 | (uint32_t)h[o + 2] << 16 | (uint32_t)h[o + 3] << 24; };
    const int W = (int32_t)u32(18), H0 = (int32_t)u32(22), H = std::abs(H0);
    if ((h[28] | h[29] << 8) != 24 || W <= 0 || H <= 0 || W > 16384 || H > 16384) return false;
    im.W = W; im.H = H; im.px.resize((size_t)W * H * 3);
    std::vector<uint8_t> row(((size_t)W * 3 + 3) & ~(size_t)3);
    std::fseek(f, (long)u32(10), SEEK_SET);
    for (int i = 0; i < H; ++i) {
        if (std::fread(row.data(), 1, row.size(), f) != row.size()) return false;
        uint8_t* o = &im.px[(size_t)(H0 > 0 ? H - 1 - i : i) * W * 3];
        for (int x = 0; x < W; ++x) { o[x * 3] = row[x * 3 + 2]; o[x * 3 + 1] = row[x * 3 + 1]; o[x * 3 + 2] = row[x * 3]; }
    }
    return true;
}
}  // namespace lg::sim
