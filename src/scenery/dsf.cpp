// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "scenery/dsf.h"
#include "scenery/unlzma.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace lg::scen {
namespace {

constexpr uint32_t atom_id(const char* s) { return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint8_t(s[3]); }

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    bool need(size_t n) {
        if (ok && size_t(end - p) >= n) return true;
        ok = false;
        return false;
    }
    uint8_t u8() { return need(1) ? *p++ : 0; }
    uint16_t u16() { uint16_t v = 0; if (need(2)) { std::memcpy(&v, p, 2); p += 2; } return v; }
    uint32_t u32() { uint32_t v = 0; if (need(4)) { std::memcpy(&v, p, 4); p += 4; } return v; }
    float f32() { float v = 0; if (need(4)) { std::memcpy(&v, p, 4); p += 4; } return v; }
    void skip(size_t n) { if (need(n)) p += n; }
};

struct Atom { uint32_t id; const uint8_t* body; const uint8_t* end; };

// Iterates atoms in [b, e). Stops (without error) at a truncated atom.
template <class F> void for_atoms(const uint8_t* b, const uint8_t* e, F&& f) {
    while (e - b >= 8) {
        uint32_t id, len;
        std::memcpy(&id, b, 4);
        std::memcpy(&len, b + 4, 4);
        if (len < 8 || len > size_t(e - b)) return;
        f(Atom{id, b + 8, b + len});
        b += len;
    }
}

std::vector<std::string> string_table(const uint8_t* b, const uint8_t* e) {
    std::vector<std::string> out;
    const uint8_t* s = b;
    for (const uint8_t* p = b; p < e; ++p)
        if (*p == 0) { out.emplace_back((const char*)s, size_t(p - s)); s = p + 1; }
    return out;
}

void parse_head(const Atom& head, DsfNet& out) {
    for_atoms(head.body, head.end, [&](const Atom& a) {
        if (a.id != atom_id("PROP")) return;
        auto t = string_table(a.body, a.end);
        for (size_t i = 0; i + 1 < t.size(); i += 2) {
            if (t[i] == "sim/overlay") out.overlay = t[i + 1] == "1";
            if (t[i] == "sim/exclude_net") {
                Rect r{};
                if (std::sscanf(t[i + 1].c_str(), "%lf/%lf/%lf/%lf", &r.west, &r.south, &r.east, &r.north) == 4) out.exclude_net.push_back(r);
            }
        }
    });
}

// A 32-bit point pool: planes of raw values, decoded (RLE and/or differenced).
struct Pool32 { uint32_t count = 0; std::vector<std::vector<uint32_t>> planes; std::vector<float> scal; };

bool decode_pool32(const Atom& a, Pool32& pool) {
    Reader r{a.body, a.end};
    pool.count = r.u32();
    uint32_t nplanes = r.u8();
    if (!r.ok || pool.count > (1u << 26)) return false;
    pool.planes.assign(nplanes, {});
    for (auto& v : pool.planes) {
        uint8_t enc = r.u8();
        v.resize(pool.count);
        if (enc & 2) {  // run-length encoded
            uint32_t i = 0;
            while (i < pool.count && r.ok) {
                uint8_t c = r.u8();
                uint32_t n = c & 0x7f;
                if (i + n > pool.count) return false;
                if (c & 0x80) {
                    uint32_t val = r.u32();
                    for (uint32_t k = 0; k < n; ++k) v[i++] = val;
                } else {
                    if (!r.need(size_t(n) * 4)) return false;
                    std::memcpy(&v[i], r.p, size_t(n) * 4);
                    r.p += size_t(n) * 4;
                    i += n;
                }
            }
        } else {
            if (!r.need(size_t(pool.count) * 4)) return false;
            if (pool.count) std::memcpy(v.data(), r.p, size_t(pool.count) * 4);
            r.p += size_t(pool.count) * 4;
        }
        if (enc & 1) {  // differenced: running sum, wrapping
            uint32_t acc = 0;
            for (auto& x : v) { acc += x; x = acc; }
        }
        if (!r.ok) return false;
    }
    return true;
}

double plane_value(const Pool32& p, uint32_t plane, uint32_t i) {
    double raw = p.planes[plane][i];
    float scale = plane * 2 + 1 < p.scal.size() ? p.scal[plane * 2] : 0.0f;
    float offset = plane * 2 + 1 < p.scal.size() ? p.scal[plane * 2 + 1] : 0.0f;
    return scale != 0.0f ? raw / 4294967295.0 * scale + offset : raw + offset;
}

}  // namespace

bool read_dsf_mem(const uint8_t* data, size_t size, DsfNet& out, std::string& err) {
    out = DsfNet{};
    if (size >= 6 && std::memcmp(data, "7z\xBC\xAF\x27\x1C", 6) == 0) { out.compressed = true; return true; }
    if (size < 12 + 16 || std::memcmp(data, "XPLNEDSF", 8) != 0) { err = "not a DSF file"; return false; }
    const uint8_t* b = data + 12;
    const uint8_t* e = data + size - 16;  // trailing MD5

    std::vector<Pool32> pools;
    size_t scal_i = 0;
    Atom cmds{0, nullptr, nullptr};
    for_atoms(b, e, [&](const Atom& a) {
        if (a.id == atom_id("HEAD")) parse_head(a, out);
        else if (a.id == atom_id("DEFN")) {
            for_atoms(a.body, a.end, [&](const Atom& d) {
                if (d.id == atom_id("NETW")) out.net_defs = string_table(d.body, d.end);
            });
        } else if (a.id == atom_id("GEOD")) {
            for_atoms(a.body, a.end, [&](const Atom& g) {
                if (g.id == atom_id("PO32")) {
                    pools.emplace_back();
                    if (!decode_pool32(g, pools.back())) { err = "bad PO32 pool"; pools.back() = Pool32{}; }
                } else if (g.id == atom_id("SC32")) {
                    if (scal_i < pools.size()) {
                        size_t n = size_t(g.end - g.body) / 4;
                        pools[scal_i].scal.resize(n);
                        if (n) std::memcpy(pools[scal_i].scal.data(), g.body, n * 4);
                    }
                    ++scal_i;
                }
            });
        } else if (a.id == atom_id("CMDS")) cmds = a;
    });
    if (!err.empty()) return false;
    if (!cmds.body) return true;  // no commands: nothing placed

    Reader r{cmds.body, cmds.end};
    uint32_t pool = 0, junction_offset = 0, def = 0, subtype = 0;
    std::vector<uint32_t> idx;
    auto emit = [&]() {
        if (pool >= pools.size() || idx.size() < 2) return;
        const Pool32& p = pools[pool];
        if (p.planes.size() < 2) return;
        Chain c{def, subtype, (uint32_t)out.pts.size(), 0};
        for (uint32_t i : idx) {
            if (i >= p.count) return;  // corrupt index: drop the chain
        }
        for (uint32_t i : idx) out.pts.push_back({plane_value(p, 0, i), plane_value(p, 1, i)});
        c.count = (uint32_t)idx.size();
        out.chains.push_back(c);
        if (p.planes.size() >= 4 && p.planes[3][idx.back()] != 0) ++out.chains_ending_on_junction;
    };
    while (r.p < r.end && r.ok) {
        uint8_t op = r.u8();
        switch (op) {
            case 1: pool = r.u16(); break;
            case 2: junction_offset = r.u32(); break;
            case 3: def = r.u8(); break;
            case 4: def = r.u16(); break;
            case 5: def = r.u32(); break;
            case 6: subtype = r.u8(); break;
            case 7: r.skip(2); break;
            case 8: r.skip(4); break;
            case 9: {
                uint8_t n = r.u8();
                idx.clear();
                for (int k = 0; k < n; ++k) idx.push_back(r.u16() + junction_offset);
                emit();
                break;
            }
            case 10: {
                uint16_t first = r.u16(), last = r.u16();  // [first, last)
                idx.clear();
                for (uint32_t k = first; k < last; ++k) idx.push_back(k + junction_offset);
                emit();
                break;
            }
            case 11: {
                uint8_t n = r.u8();
                idx.clear();
                for (int k = 0; k < n; ++k) idx.push_back(r.u32() + junction_offset);
                emit();
                break;
            }
            case 12: { r.skip(2); uint8_t n = r.u8(); r.skip(size_t(n) * 2); break; }
            case 13: r.skip(6); break;
            case 14: {
                r.skip(2);
                uint8_t w = r.u8();
                for (int k = 0; k < w && r.ok; ++k) { uint8_t n = r.u8(); r.skip(size_t(n) * 2); }
                break;
            }
            case 15: { r.skip(2); uint8_t n = r.u8(); r.skip(size_t(n + 1) * 2); break; }
            case 16: break;
            case 17: r.skip(1); break;
            case 18: r.skip(9); break;
            case 23: case 26: case 29: { uint8_t n = r.u8(); r.skip(size_t(n) * 2); break; }
            case 24: case 27: case 30: { uint8_t n = r.u8(); r.skip(size_t(n) * 4); break; }
            case 25: case 28: case 31: r.skip(4); break;
            case 32: { uint8_t n = r.u8(); r.skip(n); break; }
            case 33: { uint16_t n = r.u16(); r.skip(n); break; }
            case 34: { uint32_t n = r.u32(); r.skip(n); break; }
            default: err = "unknown DSF command " + std::to_string(op); return false;
        }
    }
    if (!r.ok) { err = "truncated DSF command stream"; return false; }
    return true;
}

static bool slurp(const std::string& path, std::vector<uint8_t>& buf, size_t max_bytes) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    buf.clear();
    uint8_t tmp[1 << 16];
    size_t n;
    while (buf.size() < max_bytes && (n = std::fread(tmp, 1, sizeof tmp, f)) > 0) buf.insert(buf.end(), tmp, tmp + n);
    std::fclose(f);
    return true;
}

// Whole file, unpacked if it is a 7-Zip archive (X-Plane's Global Scenery). `limit` > 0: only that many
// unpacked bytes are needed.
static bool load_dsf(const std::string& path, std::vector<uint8_t>& buf, std::string& err, size_t limit = 0) {
    if (!slurp(path, buf, size_t(1) << 31)) { err = "cannot open " + path; return false; }
    if (!is_7z(buf.data(), buf.size())) return true;
    std::vector<uint8_t> raw;
    if (!un7z(buf.data(), buf.size(), raw, err, limit)) { err = path + ": " + err; return false; }
    buf.swap(raw);
    return true;
}

bool read_dsf_file(const std::string& path, DsfNet& out, std::string& err) {
    std::vector<uint8_t> buf;
    if (!load_dsf(path, buf, err)) return false;
    return read_dsf_mem(buf.data(), buf.size(), out, err);
}

// ---- terrain elevation ---------------------------------------------------------------------------
ElevAccum::ElevAccum(int lat_s, int lon_w, int n) : lat_s_(lat_s), lon_w_(lon_w), n_(n), sum_(size_t(n) * n, 0.0), cnt_(size_t(n) * n, 0) {}

void ElevAccum::add(double lon, double lat, double elev_m) {
    if (!(elev_m > -1000.0 && elev_m < 9000.0)) return;  // raster marker / garbage
    int i = (int)std::floor((lon - lon_w_) * n_), j = (int)std::floor((lat - lat_s_) * n_);
    if (i < 0 || j < 0 || i >= n_ || j >= n_) return;
    sum_[size_t(j) * n_ + i] += elev_m;
    ++cnt_[size_t(j) * n_ + i];
    ++samples_;
}

ElevGrid ElevAccum::finish() const {
    ElevGrid g;
    g.n = n_;
    g.lat_s = lat_s_;
    g.lon_w = lon_w_;
    g.samples = samples_;
    g.h.assign(size_t(n_) * n_, 0.0f);
    if (!samples_) return g;
    // Pyramid of sums: level k has n >> k cells per side.
    std::vector<std::vector<double>> s{sum_};
    std::vector<std::vector<uint32_t>> c{cnt_};
    for (int m = n_; m > 1; m = (m + 1) / 2) {
        int mm = (m + 1) / 2;
        std::vector<double> s2(size_t(mm) * mm, 0.0);
        std::vector<uint32_t> c2(size_t(mm) * mm, 0);
        for (int j = 0; j < m; ++j)
            for (int i = 0; i < m; ++i) {
                s2[size_t(j / 2) * mm + i / 2] += s.back()[size_t(j) * m + i];
                c2[size_t(j / 2) * mm + i / 2] += c.back()[size_t(j) * m + i];
            }
        s.push_back(std::move(s2));
        c.push_back(std::move(c2));
    }
    for (int j = 0; j < n_; ++j)
        for (int i = 0; i < n_; ++i) {
            int m = n_, ii = i, jj = j;
            for (size_t k = 0; k < s.size(); ++k) {
                uint32_t cn = c[k][size_t(jj) * m + ii];
                if (cn) { g.h[size_t(j) * n_ + i] = (float)(s[k][size_t(jj) * m + ii] / cn); break; }
                m = (m + 1) / 2;
                ii /= 2;
                jj /= 2;
            }
        }
    return g;
}

float ElevGrid::at(double lat, double lon) const {
    if (!ok()) return 0.0f;
    if (n == 1) return h[0];
    double fx = std::clamp((lon - lon_w) * n - 0.5, 0.0, double(n - 1));
    double fy = std::clamp((lat - lat_s) * n - 0.5, 0.0, double(n - 1));
    int i = std::min((int)fx, n - 2), j = std::min((int)fy, n - 2);
    double tx = fx - i, ty = fy - j;
    auto H = [&](int a, int b) { return (double)h[size_t(b) * n + a]; };
    return (float)((H(i, j) * (1 - tx) + H(i + 1, j) * tx) * (1 - ty) + (H(i, j + 1) * (1 - tx) + H(i + 1, j + 1) * tx) * ty);
}

namespace {
struct Pool16 { uint32_t count = 0; std::vector<std::vector<uint16_t>> planes; std::vector<float> scal; };

bool decode_pool16(const Atom& a, Pool16& pool) {
    Reader r{a.body, a.end};
    pool.count = r.u32();
    uint32_t nplanes = r.u8();
    if (!r.ok || pool.count > (1u << 26)) return false;
    pool.planes.assign(nplanes, {});
    for (auto& v : pool.planes) {
        uint8_t enc = r.u8();
        v.resize(pool.count);
        if (enc & 2) {
            uint32_t i = 0;
            while (i < pool.count && r.ok) {
                uint8_t c = r.u8();
                uint32_t n = c & 0x7f;
                if (i + n > pool.count) return false;
                if (c & 0x80) {
                    uint16_t val = r.u16();
                    for (uint32_t k = 0; k < n; ++k) v[i++] = val;
                } else {
                    if (!r.need(size_t(n) * 2)) return false;
                    std::memcpy(&v[i], r.p, size_t(n) * 2);
                    r.p += size_t(n) * 2;
                    i += n;
                }
            }
        } else {
            if (!r.need(size_t(pool.count) * 2)) return false;
            if (pool.count) std::memcpy(v.data(), r.p, size_t(pool.count) * 2);
            r.p += size_t(pool.count) * 2;
        }
        if (enc & 1) {
            uint16_t acc = 0;
            for (auto& x : v) { acc = uint16_t(acc + x); x = acc; }
        }
        if (!r.ok) return false;
    }
    return true;
}

double plane16(const Pool16& p, uint32_t plane, uint32_t i) {
    double raw = p.planes[plane][i];
    float scale = plane * 2 + 1 < p.scal.size() ? p.scal[plane * 2] : 0.0f;
    float offset = plane * 2 + 1 < p.scal.size() ? p.scal[plane * 2 + 1] : 0.0f;
    return scale != 0.0f ? raw / 65535.0 * scale + offset : raw + offset;
}
}  // namespace

bool read_dsf_elevation_mem(const uint8_t* data, size_t size, int lat_s, int lon_w, int n, ElevGrid& out, std::string& err) {
    ElevAccum acc(lat_s, lon_w, n);
    out = acc.finish();
    if (size >= 6 && std::memcmp(data, "7z\xBC\xAF\x27\x1C", 6) == 0) return true;
    if (size < 12 + 16 || std::memcmp(data, "XPLNEDSF", 8) != 0) { err = "not a DSF file"; return false; }
    std::vector<Pool16> pools;
    size_t scal_i = 0;
    for_atoms(data + 12, data + size - 16, [&](const Atom& a) {
        if (a.id != atom_id("GEOD")) return;
        for_atoms(a.body, a.end, [&](const Atom& g) {
            if (g.id == atom_id("POOL")) {
                pools.emplace_back();
                if (!decode_pool16(g, pools.back())) pools.back() = Pool16{};
            } else if (g.id == atom_id("SCAL")) {
                if (scal_i < pools.size()) {
                    size_t k = size_t(g.end - g.body) / 4;
                    pools[scal_i].scal.resize(k);
                    if (k) std::memcpy(pools[scal_i].scal.data(), g.body, k * 4);
                }
                ++scal_i;
            }
        });
    });
    for (const Pool16& p : pools) {
        if (p.planes.size() < 5) continue;  // terrain pools: lon, lat, elevation, normal x, normal y [, s, t]
        for (uint32_t i = 0; i < p.count; ++i) acc.add(plane16(p, 0, i), plane16(p, 1, i), plane16(p, 2, i));
    }
    out = acc.finish();
    return true;
}

bool read_dsf_elevation_file(const std::string& path, int lat_s, int lon_w, int n, ElevGrid& out, std::string& err) {
    std::vector<uint8_t> buf;
    if (!load_dsf(path, buf, err)) return false;
    return read_dsf_elevation_mem(buf.data(), buf.size(), lat_s, lon_w, n, out, err);
}

bool read_dsf_header_file(const std::string& path, DsfNet& out, std::string& err) {
    out = DsfNet{};
    std::vector<uint8_t> buf;
    if (!slurp(path, buf, 1 << 16)) { err = "cannot open " + path; return false; }
    if (is_7z(buf.data(), buf.size())) {  // the archive index is at the end: read it all, unpack only the start
        if (!load_dsf(path, buf, err, 1 << 16)) return false;
        out.compressed = true;
    }
    if (buf.size() < 12 || std::memcmp(buf.data(), "XPLNEDSF", 8) != 0) { err = "not a DSF file"; return false; }
    for_atoms(buf.data() + 12, buf.data() + buf.size(), [&](const Atom& a) {
        if (a.id == atom_id("HEAD")) parse_head(a, out);
    });
    return true;
}

}  // namespace lg::scen
