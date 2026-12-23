// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/tile_cache.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace lg::spike {

namespace {
constexpr char kMagic[4] = {'L', 'G', 'T', 'C'};
constexpr uint32_t kFormat = 3;  // 3: with the ground heights of hills.h
#pragma pack(push, 1)
struct PackedLamp {
    int32_t dlat, dlon;  // 1e-7 degree from the tile's south-west corner
    float ground, head;
    uint8_t kind, color, level;
    uint8_t far_road;  // bit 0: far_only, bits 1-2: road class
    uint8_t dir, step, gap, block;
};
#pragma pack(pop)
static_assert(sizeof(PackedLamp) == 24, "packed lamp");

bool put(FILE* f, const void* p, size_t n) { return std::fwrite(p, 1, n, f) == n; }
bool get(FILE* f, void* p, size_t n) { return std::fread(p, 1, n, f) == n; }
bool put_str(FILE* f, const std::string& s) {
    uint32_t n = (uint32_t)s.size();
    return put(f, &n, 4) && put(f, s.data(), n);
}
bool get_str(FILE* f, std::string& s, uint32_t max = 1u << 20) {
    uint32_t n = 0;
    if (!get(f, &n, 4) || n > max) return false;
    s.resize(n);
    return n == 0 || get(f, &s[0], n);
}
FILE* open_file(const std::string& path, const char* mode) {
#ifdef _WIN32
    std::wstring w = fs::u8path(path).wstring(), m(mode, mode + std::strlen(mode));
    return _wfopen(w.c_str(), m.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}
}  // namespace

uint64_t fnv1a(const std::string& s, uint64_t h) {
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

std::string file_sig(const std::string& path) {
    std::error_code ec;
    const fs::path p = fs::u8path(path);
    const auto size = fs::file_size(p, ec);
    if (ec) return path + "|-";
    const auto t = fs::last_write_time(p, ec);
    if (ec) return path + "|-";
    return path + "|" + std::to_string((unsigned long long)size) + "|" + std::to_string((long long)t.time_since_epoch().count());
}

std::string cache_file_name(int lat, int lon, const std::string& key) {
    char b[64];
    std::snprintf(b, sizeof b, "%+03d%+04d_%016llx.lgc", lat, lon, (unsigned long long)fnv1a(key));
    return b;
}

bool cache_save(const std::string& path, const std::string& key, int lat, int lon, const std::vector<lamps::RoadLamp>& lamps,
                const std::vector<float>& ground, double road_km, const std::vector<std::string>& deps, const HillTile* hills) {
    if (ground.size() != lamps.size()) return false;
    const std::string tmp = path + ".tmp";
    FILE* f = open_file(tmp, "wb");
    if (!f) return false;
    bool ok = put(f, kMagic, 4) && put(f, &kFormat, 4) && put_str(f, key);
    const uint32_t nd = (uint32_t)deps.size();
    ok = ok && put(f, &nd, 4);
    for (const auto& d : deps) ok = ok && put_str(f, file_sig(d));
    const uint64_t n = lamps.size();
    ok = ok && put(f, &road_km, 8) && put(f, &n, 8);
    std::vector<PackedLamp> buf;
    buf.reserve(std::min<uint64_t>(n, 65536));
    for (size_t i = 0; ok && i < n; ++i) {
        const auto& l = lamps[i];
        buf.push_back({(int32_t)std::lround((l.lat - lat) * 1e7), (int32_t)std::lround((l.lon - lon) * 1e7), ground[i], l.head_m, l.kind, l.color,
                       l.level, (uint8_t)((l.far_only ? 1 : 0) | (l.road & 3) << 1), l.dir, l.step, l.gap, l.block});
        if (buf.size() == 65536 || i + 1 == n) {
            ok = put(f, buf.data(), buf.size() * sizeof(PackedLamp));
            buf.clear();
        }
    }
    const uint32_t nh = hills ? (uint32_t)hills->low.size() : 0;
    ok = ok && put(f, &nh, 4) && (!nh || put(f, hills->low.data(), nh * 2));
    const uint32_t end = 0x454E4421;  // "!DNE": written last, so a cut-off file is never taken
    ok = ok && put(f, &end, 4);
    ok = (std::fclose(f) == 0) && ok;
    std::error_code ec;
    if (!ok) { fs::remove(fs::u8path(tmp), ec); return false; }
    fs::rename(fs::u8path(tmp), fs::u8path(path), ec);
    if (ec) { fs::remove(fs::u8path(tmp), ec); return false; }
    return true;
}

bool cache_load(const std::string& path, const std::string& key, int lat, int lon, CachedTile& t, std::string* why) {
    auto fail = [&](const char* w) { if (why) *why = w; return false; };
    FILE* f = open_file(path, "rb");
    if (!f) return fail("no file");
    struct Closer { FILE* f; ~Closer() { std::fclose(f); } } closer{f};
    char magic[4];
    uint32_t fmt = 0;
    std::string k;
    if (!get(f, magic, 4) || std::memcmp(magic, kMagic, 4) != 0 || !get(f, &fmt, 4) || fmt != kFormat) return fail("other format");
    if (!get_str(f, k) || k != key) return fail("other settings or scenery");
    uint32_t nd = 0;
    if (!get(f, &nd, 4) || nd > 100000) return fail("broken");
    t.deps.clear();
    for (uint32_t i = 0; i < nd; ++i) {
        std::string sig;
        if (!get_str(f, sig, 1 << 16)) return fail("broken");
        const size_t bar = sig.find('|');
        if (bar == std::string::npos) return fail("broken");
        const std::string p = sig.substr(0, bar);
        if (file_sig(p) != sig) return fail("a scenery file changed");
        t.deps.push_back(p);
    }
    uint64_t n = 0;
    if (!get(f, &t.road_km, 8) || !get(f, &n, 8) || n > 50000000ull) return fail("broken");
    t.lamps.resize((size_t)n);
    t.ground.resize((size_t)n);
    std::vector<PackedLamp> buf(65536);
    for (uint64_t i = 0; i < n;) {
        const size_t m = (size_t)std::min<uint64_t>(n - i, buf.size());
        if (!get(f, buf.data(), m * sizeof(PackedLamp))) return fail("cut off");
        for (size_t j = 0; j < m; ++j, ++i) {
            const PackedLamp& p = buf[j];
            auto& l = t.lamps[(size_t)i];
            l = lamps::RoadLamp{};
            l.lat = lat + p.dlat * 1e-7;
            l.lon = lon + p.dlon * 1e-7;
            l.head_m = p.head;
            l.kind = p.kind;
            l.color = p.color;
            l.level = p.level;
            l.far_only = p.far_road & 1;
            l.road = (p.far_road >> 1) & 3;
            l.dir = p.dir;
            l.step = p.step;
            l.gap = p.gap;
            l.block = p.block;
            t.ground[(size_t)i] = p.ground;
        }
    }
    uint32_t end = 0, nh = 0;
    if (!get(f, &nh, 4) || (nh && nh != (uint32_t)HillTile::kN * HillTile::kN)) return fail("cut off");
    if (nh) {
        auto h = std::make_shared<HillTile>();
        h->low.resize(nh);
        if (!get(f, h->low.data(), nh * 2)) return fail("cut off");
        t.hills = std::move(h);
    }
    if (!get(f, &end, 4) || end != 0x454E4421) return fail("cut off");
    return true;
}

void cache_touch(const std::string& path) {
    std::error_code ec;
    fs::last_write_time(fs::u8path(path), fs::file_time_type::clock::now(), ec);
}

// Whether the file was written under a key that starts like this.
static bool key_starts(const fs::path& p, const std::string& start) {
    FILE* f = open_file(p.u8string(), "rb");
    if (!f) return true;  // in use: leave it
    char magic[4];
    uint32_t fmt = 0;
    std::string k;
    const bool ok = get(f, magic, 4) && std::memcmp(magic, kMagic, 4) == 0 && get(f, &fmt, 4) && fmt == kFormat && get_str(f, k) && k.compare(0, start.size(), start) == 0;
    std::fclose(f);
    return ok;
}

uint64_t cache_trim(const std::string& dir, uint64_t max_bytes, size_t* removed, const std::string& key_start) {
    struct E { fs::path p; uint64_t size; fs::file_time_type t; };
    std::vector<E> files;
    uint64_t total = 0;
    size_t n = 0;
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        const std::string ext = p.extension().string();
        if (ext != ".lgc" && ext != ".tmp") continue;
        std::error_code e2;
        const uint64_t sz = fs::file_size(p, e2);
        if (e2) continue;
        if (ext == ".tmp") { fs::remove(p, e2); continue; }  // left over from a crash
        if (!key_start.empty() && !key_starts(p, key_start) && fs::remove(p, e2)) { ++n; continue; }
        files.push_back({p, sz, fs::last_write_time(p, e2)});
        total += sz;
    }
    if (total > max_bytes) {
        std::sort(files.begin(), files.end(), [](const E& a, const E& b) { return a.t < b.t; });
        for (const E& e : files) {
            if (total <= max_bytes / 5 * 4) break;
            std::error_code e2;
            if (fs::remove(e.p, e2)) { total -= e.size; ++n; }
        }
    }
    if (removed) *removed = n;
    return total;
}

}  // namespace lg::spike
