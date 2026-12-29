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

// Adds what is in the file from byte `from` on, up to max_bytes in `buf`.
static void read_on(FILE* f, size_t from, std::vector<uint8_t>& buf, size_t max_bytes) {
    std::fseek(f, 0, SEEK_END);
    const long end = std::ftell(f);
    std::fseek(f, (long)from, SEEK_SET);
    buf.resize(from);
    if (end >= 0) {
        buf.resize(std::max(from, std::min((size_t)end, max_bytes)));
        buf.resize(from + std::fread(buf.data() + from, 1, buf.size() - from, f));
        return;
    }
    uint8_t tmp[1 << 16];  // no size to be had
    size_t n;
    while (buf.size() < max_bytes && (n = std::fread(tmp, 1, std::min(sizeof tmp, max_bytes - buf.size()), f)) > 0) buf.insert(buf.end(), tmp, tmp + n);
}
static bool slurp(const std::string& path, std::vector<uint8_t>& buf, size_t max_bytes) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    read_on(f, 0, buf, max_bytes);
    std::fclose(f);
    return true;
}
constexpr size_t kMostBytes = (size_t(1) << 31) - 1;

// The file's bytes in `buf` (all, or its first ones), unpacked if it is a 7-Zip archive (X-Plane's Global Scenery). `limit` > 0: only
// that many unpacked bytes are needed.
static bool unpack(const std::string& path, std::vector<uint8_t>& buf, std::string& err, size_t limit = 0) {
    if (!is_7z(buf.data(), buf.size())) return true;
    std::vector<uint8_t> raw;
    if (!un7z(buf.data(), buf.size(), raw, err, limit)) { err = path + ": " + err; return false; }
    buf.swap(raw);
    return true;
}
static bool load_dsf(const std::string& path, std::vector<uint8_t>& buf, std::string& err, size_t limit = 0) {
    if (!slurp(path, buf, kMostBytes)) { err = "cannot open " + path; return false; }
    return unpack(path, buf, err, limit);
}

// Where the definitions end, if `buf`, the start of a file, has them all; `net`: with road types among them. 0: more has to be read.
static size_t definitions(const std::vector<uint8_t>& buf, bool& net) {
    if (buf.size() < 20 || std::memcmp(buf.data(), "XPLNEDSF", 8) != 0) return 0;
    size_t at = 12;
    for (;;) {
        if (buf.size() < at + 8) return 0;
        uint32_t id, len;
        std::memcpy(&id, &buf[at], 4);
        std::memcpy(&len, &buf[at + 4], 4);
        if ((id != atom_id("HEAD") && id != atom_id("DEFN")) || len < 8 || len > buf.size() - at) return 0;
        const uint8_t* body = &buf[at] + 8;
        at += len;
        if (id != atom_id("DEFN")) continue;
        net = false;
        for_atoms(body, buf.data() + at, [&](const Atom& d) { net |= d.id == atom_id("NETW") && d.end > d.body; });
        return at;
    }
}

bool read_dsf_file(const std::string& path, DsfNet& out, std::string& err, Unpacked* keep) {
    std::vector<uint8_t> buf;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open " + path; return false; }
    // Most overlays hold no roads, but tens of megabytes of houses and trees: their start tells.
    read_on(f, 0, buf, 1 << 18);
    bool net = true;
    if (const size_t defs = definitions(buf, net); defs && !net) {
        std::fclose(f);
        out = DsfNet{};
        for_atoms(buf.data() + 12, buf.data() + defs, [&](const Atom& a) { if (a.id == atom_id("HEAD")) parse_head(a, out); });
        return true;
    }
    read_on(f, buf.size(), buf, kMostBytes);
    std::fclose(f);
    const bool packed = is_7z(buf.data(), buf.size());
    if (!unpack(path, buf, err)) return false;
    const bool ok = read_dsf_mem(buf.data(), buf.size(), out, err);
    if (packed && keep) { keep->path = path; keep->bytes = std::move(buf); }
    return ok;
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

uint8_t WaterMask::at(double lat, double lon) const {
    if (!ok()) return 0;
    int i = (int)std::floor((lon - lon_w) * n), j = (int)std::floor((lat - lat_s) * n);
    if (i < 0 || j < 0 || i >= n || j >= n) return 0;
    return cell[size_t(j) * n + i];
}
double WaterMask::water_share() const {
    if (!ok()) return 0;
    size_t w = 0;
    for (uint8_t c : cell) w += c != 0;
    return (double)w / cell.size();
}

namespace {
// Marks the cells whose centre lies inside triangle (a, b, c), given in lon/lat.
void raster_tri(WaterMask& m, const LL& a, const LL& b, const LL& c) {
    const int n = m.n;
    auto gx = [&](double lon) { return (lon - m.lon_w) * n - 0.5; };  // cell centre i sits at gx = i
    auto gy = [&](double lat) { return (lat - m.lat_s) * n - 0.5; };
    double ax = gx(a.lon), ay = gy(a.lat), bx = gx(b.lon), by = gy(b.lat), cx = gx(c.lon), cy = gy(c.lat);
    int x0 = std::max(0, (int)std::ceil(std::min({ax, bx, cx}))), x1 = std::min(n - 1, (int)std::floor(std::max({ax, bx, cx})));
    int y0 = std::max(0, (int)std::ceil(std::min({ay, by, cy}))), y1 = std::min(n - 1, (int)std::floor(std::max({ay, by, cy})));
    if (x0 > x1 || y0 > y1) return;
    double area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (std::fabs(area) < 1e-12) return;
    const double s = area > 0 ? 1.0 : -1.0, eps = -1e-9;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            double w0 = ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) * s;
            double w1 = ((cx - bx) * (y - by) - (cy - by) * (x - bx)) * s;
            double w2 = ((ax - cx) * (y - cy) - (ay - cy) * (x - cx)) * s;
            if (w0 >= eps && w1 >= eps && w2 >= eps) m.cell[size_t(y) * n + x] = 1;
        }
}

// Water cells further than deep_m from the nearest land cell become 2 (two-pass chamfer distance).
void mark_deep(WaterMask& m, double deep_m) {
    const int n = m.n;
    const double dy = 110574.0 / n, dx = std::max(1.0, 111320.0 * std::cos((m.lat_s + 0.5) * 3.14159265358979 / 180.0) / n), dd = std::hypot(dx, dy);
    std::vector<float> d(size_t(n) * n);
    for (size_t k = 0; k < d.size(); ++k) d[k] = m.cell[k] ? 1e9f : 0.0f;
    auto relax = [&](int x, int y, int ox, int oy, double w) {
        int a = x + ox, b = y + oy;
        if (a < 0 || b < 0 || a >= n || b >= n) return;
        float v = d[size_t(b) * n + a] + (float)w;
        float& here = d[size_t(y) * n + x];
        if (v < here) here = v;
    };
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            relax(x, y, -1, 0, dx); relax(x, y, 0, -1, dy); relax(x, y, -1, -1, dd); relax(x, y, 1, -1, dd);
        }
    for (int y = n - 1; y >= 0; --y)
        for (int x = n - 1; x >= 0; --x) {
            relax(x, y, 1, 0, dx); relax(x, y, 0, 1, dy); relax(x, y, 1, 1, dd); relax(x, y, -1, 1, dd);
        }
    // The tile edge is not land: a water tile next to a land tile counts as deep only by its own cells.
    for (size_t k = 0; k < d.size(); ++k)
        if (m.cell[k] && d[k] > deep_m) m.cell[k] = 2;
}
}  // namespace

bool read_dsf_elevation_mem(const uint8_t* data, size_t size, int lat_s, int lon_w, int n, ElevGrid& out, std::string& err) {
    WaterMask none;
    return read_dsf_terrain_mem(data, size, lat_s, lon_w, n, out, 0, 0, none, err);
}

bool read_dsf_terrain_mem(const uint8_t* data, size_t size, int lat_s, int lon_w, int n, ElevGrid& out, int water_n, double deep_m, WaterMask& water,
                          std::string& err, GroundMesh* mesh) {
    ElevAccum acc(lat_s, lon_w, n);
    out = acc.finish();
    water = WaterMask{};
    if (size >= 6 && std::memcmp(data, "7z\xBC\xAF\x27\x1C", 6) == 0) return true;
    if (size < 12 + 16 || std::memcmp(data, "XPLNEDSF", 8) != 0) { err = "not a DSF file"; return false; }
    std::vector<Pool16> pools;
    std::vector<std::string> terrains;
    size_t scal_i = 0;
    Atom cmds{0, nullptr, nullptr};
    for_atoms(data + 12, data + size - 16, [&](const Atom& a) {
        if (a.id == atom_id("DEFN")) {
            for_atoms(a.body, a.end, [&](const Atom& d) {
                if (d.id == atom_id("TERT")) terrains = string_table(d.body, d.end);
            });
        } else if (a.id == atom_id("GEOD")) {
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
        } else if (a.id == atom_id("CMDS")) cmds = a;
    });
    for (const Pool16& p : pools) {
        if (p.planes.size() < 5) continue;  // terrain pools: lon, lat, elevation, normal x, normal y [, s, t]
        for (uint32_t i = 0; i < p.count; ++i) acc.add(plane16(p, 0, i), plane16(p, 1, i), plane16(p, 2, i));
    }
    out = acc.finish();
    if (water_n <= 0) mesh = nullptr;
    if (water_n <= 0 || !cmds.body) return true;
    std::vector<uint32_t> first(pools.size(), 0);  // corner number of each pool's first point
    if (mesh) {
        *mesh = GroundMesh{};
        size_t total = 0;
        for (const Pool16& p : pools) if (p.planes.size() >= 5) total += p.count;
        mesh->v.reserve(total * 3);
        for (size_t k = 0; k < pools.size(); ++k) {
            const Pool16& p = pools[k];
            first[k] = (uint32_t)(mesh->v.size() / 3);
            if (p.planes.size() < 5) continue;
            for (uint32_t i = 0; i < p.count; ++i) {
                const double h = plane16(p, 2, i);
                mesh->v.push_back((float)(plane16(p, 0, i) - lon_w));
                mesh->v.push_back((float)(plane16(p, 1, i) - lat_s));
                mesh->v.push_back(h > -1000.0 && h < 9000.0 ? (float)h : NAN);
            }
        }
    }

    // Walk the terrain patches: rasterize the triangles of water terrain, and keep all those of the ground.
    std::vector<uint8_t> is_water(terrains.size(), 0);
    bool any = false;
    for (size_t i = 0; i < terrains.size(); ++i) {
        std::string t = terrains[i];
        for (auto& c : t) c = (char)std::tolower((unsigned char)c);
        if (t == "terrain_water") { is_water[i] = 1; any = true; }
    }
    WaterMask m;
    m.n = water_n;
    m.lat_s = lat_s;
    m.lon_w = lon_w;
    m.cell.assign(size_t(water_n) * water_n, 0);
    if (!any && !mesh) { water = std::move(m); return true; }  // no water terrain in this mesh: all land
    Reader r{cmds.body, cmds.end};
    uint32_t pool = 0, def = 0;
    bool in_water = false, ground = false;  // ground: the patch is what X-Plane stands on, not something drawn over it
    struct Corner { LL at; uint32_t id; };
    auto pt = [&](uint32_t pl, uint32_t i, Corner& o) {
        if (pl >= pools.size() || pools[pl].planes.size() < (ground ? 5u : 2u) || i >= pools[pl].count) return false;
        o = {{plane16(pools[pl], 0, i), plane16(pools[pl], 1, i)}, first[pl] + i};
        return true;
    };
    std::vector<Corner> v;  // vertices of the current command
    auto flush = [&](int mode) {  // 0 triangles, 1 strip, 2 fan
        for (size_t k = 0; k + 2 < v.size(); k += (mode == 0 ? 3 : 1)) {
            const Corner& a = mode == 2 ? v[0] : v[k];
            if (in_water) {
                ++m.water_tris;
                raster_tri(m, a.at, v[k + 1].at, v[k + 2].at);
            }
            if (ground) mesh->tri.insert(mesh->tri.end(), {a.id, v[k + 1].id, v[k + 2].id});
        }
    };
    auto read16 = [&](uint32_t cnt, int mode) {
        v.clear();
        Corner o;
        for (uint32_t k = 0; k < cnt && r.ok; ++k) { uint16_t i = r.u16(); if ((in_water || ground) && pt(pool, i, o)) v.push_back(o); }
        if (v.size() == cnt) flush(mode);
    };
    auto read_cross = [&](uint32_t cnt, int mode) {
        v.clear();
        Corner o;
        for (uint32_t k = 0; k < cnt && r.ok; ++k) { uint16_t pl = r.u16(), i = r.u16(); if ((in_water || ground) && pt(pl, i, o)) v.push_back(o); }
        if (v.size() == cnt) flush(mode);
    };
    auto read_range = [&](int mode) {
        uint16_t first = r.u16(), last = r.u16();
        if (!(in_water || ground) || last <= first) return;
        v.clear();
        Corner o;
        for (uint32_t i = first; i < last; ++i) if (pt(pool, i, o)) v.push_back(o);
        if (v.size() == size_t(last - first)) flush(mode);
    };
    while (r.p < r.end && r.ok) {
        uint8_t op = r.u8();
        switch (op) {
            case 1: pool = r.u16(); break;
            case 2: r.skip(4); break;
            case 3: def = r.u8(); break;
            case 4: def = r.u16(); break;
            case 5: def = r.u32(); break;
            case 6: r.skip(1); break;
            case 7: r.skip(2); break;
            case 8: r.skip(4); break;
            case 9: { uint8_t k = r.u8(); r.skip(size_t(k) * 2); break; }
            case 10: r.skip(4); break;
            case 11: { uint8_t k = r.u8(); r.skip(size_t(k) * 4); break; }
            case 12: { r.skip(2); uint8_t k = r.u8(); r.skip(size_t(k) * 2); break; }
            case 13: r.skip(6); break;
            case 14: { r.skip(2); uint8_t w = r.u8(); for (int k = 0; k < w && r.ok; ++k) { uint8_t c = r.u8(); r.skip(size_t(c) * 2); } break; }
            case 15: { r.skip(2); uint8_t k = r.u8(); r.skip(size_t(k + 1) * 2); break; }
            case 16: in_water = def < is_water.size() && is_water[def]; break;
            case 17: { const uint8_t f = r.u8(); ground = mesh && (f & 1); in_water = def < is_water.size() && is_water[def]; break; }
            case 18: { const uint8_t f = r.u8(); r.skip(8); ground = mesh && (f & 1); in_water = def < is_water.size() && is_water[def]; break; }
            case 23: read16(r.u8(), 0); break;
            case 24: read_cross(r.u8(), 0); break;
            case 25: read_range(0); break;
            case 26: read16(r.u8(), 1); break;
            case 27: read_cross(r.u8(), 1); break;
            case 28: read_range(1); break;
            case 29: read16(r.u8(), 2); break;
            case 30: read_cross(r.u8(), 2); break;
            case 31: read_range(2); break;
            case 32: { uint8_t k = r.u8(); r.skip(k); break; }
            case 33: { uint16_t k = r.u16(); r.skip(k); break; }
            case 34: { uint32_t k = r.u32(); r.skip(k); break; }
            default: err = "unknown DSF command " + std::to_string(op); return true;  // elevation is still good; no water mask
        }
    }
    if (!r.ok) { err = "truncated DSF command stream"; return true; }
    mark_deep(m, deep_m);
    water = std::move(m);
    return true;
}

void GroundMesh::heights(int lat_s, int lon_w, const std::vector<LL>& at, std::vector<float>& out) const {
    out.assign(at.size(), NAN);
    static constexpr int N = 1024;  // the points sorted into cells of about 100 m; each triangle looks at those it touches
    auto cell = [](double d) { return std::clamp((int)std::floor(d * N), 0, N - 1); };
    std::vector<uint32_t> start((size_t)N * N + 1, 0), order(at.size());
    auto cell_of = [&](const LL& p) { return (size_t)cell(p.lat - lat_s) * N + cell(p.lon - lon_w); };
    for (const LL& p : at) ++start[cell_of(p) + 1];
    for (size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
    std::vector<uint32_t> next(start.begin(), start.end() - 1);
    for (size_t i = 0; i < at.size(); ++i) order[next[cell_of(at[i])]++] = (uint32_t)i;
    for (size_t t = 0; t + 2 < tri.size(); t += 3) {
        const float *a = &v[(size_t)tri[t] * 3], *b = &v[(size_t)tri[t + 1] * 3], *c = &v[(size_t)tri[t + 2] * 3];
        const double bx = (double)b[0] - a[0], by = (double)b[1] - a[1], cx = (double)c[0] - a[0], cy = (double)c[1] - a[1], area = bx * cy - by * cx;
        if (std::fabs(area) < 1e-14 || std::isnan(a[2] + b[2] + c[2])) continue;
        const int x0 = cell(std::min({a[0], b[0], c[0]})), x1 = cell(std::max({a[0], b[0], c[0]})), y1 = cell(std::max({a[1], b[1], c[1]}));
        for (int y = cell(std::min({a[1], b[1], c[1]})); y <= y1; ++y)
            for (size_t k = start[(size_t)y * N + x0]; k < start[(size_t)y * N + x1 + 1]; ++k) {
                const uint32_t i = order[k];
                if (!std::isnan(out[i])) continue;
                const double px = at[i].lon - lon_w - a[0], py = at[i].lat - lat_s - a[1], u = (px * cy - py * cx) / area, w = (bx * py - by * px) / area;
                constexpr double eps = -1e-4;  // corners are rounded to about a centimetre: no gaps between triangles
                if (u >= eps && w >= eps && u + w <= 1 - eps) out[i] = (float)(a[2] + u * ((double)b[2] - a[2]) + w * ((double)c[2] - a[2]));
            }
    }
}

bool read_dsf_elevation_file(const std::string& path, int lat_s, int lon_w, int n, ElevGrid& out, std::string& err) {
    std::vector<uint8_t> buf;
    if (!load_dsf(path, buf, err)) return false;
    return read_dsf_elevation_mem(buf.data(), buf.size(), lat_s, lon_w, n, out, err);
}

bool read_dsf_terrain_file(const std::string& path, int lat_s, int lon_w, int n, ElevGrid& elev, int water_n, double deep_m, WaterMask& water,
                           std::string& err, GroundMesh* mesh, Unpacked* keep) {
    std::vector<uint8_t> buf;
    if (keep && keep->path == path) { buf = std::move(keep->bytes); *keep = {}; }
    else if (!load_dsf(path, buf, err)) return false;
    return read_dsf_terrain_mem(buf.data(), buf.size(), lat_s, lon_w, n, elev, water_n, deep_m, water, err, mesh);
}

bool read_dsf_header_file(const std::string& path, DsfNet& out, std::string& err) {
    out = DsfNet{};
    std::vector<uint8_t> buf;
    if (!slurp(path, buf, 1 << 16)) { err = "cannot open " + path; return false; }
    if (is_7z(buf.data(), buf.size())) {  // the archive index is at the end: read it all, unpack only the start
        if (!load_dsf(path, buf, err, 1 << 16)) return false;
        out.compressed = true;
    }
    if (buf.size() < 20 || std::memcmp(buf.data(), "XPLNEDSF", 8) != 0) { err = "not a DSF file"; return false; }
    // The header comes first, and can be longer than that: simHeaven's landmark packs hold up to 143 KB of
    // exclusion zones over Germany. Read as far as it goes; cut off, an overlay looked like the ground itself.
    uint32_t id, len;
    std::memcpy(&id, buf.data() + 12, 4);
    std::memcpy(&len, buf.data() + 16, 4);
    if (id != atom_id("HEAD") || len < 8 || len > (1u << 28)) { err = "no DSF header"; return false; }
    const size_t need = size_t(12) + len;
    if (buf.size() < need) {
        if (out.compressed) {
            if (!load_dsf(path, buf, err, need)) return false;
        } else if (!slurp(path, buf, need)) { err = "cannot open " + path; return false; }
        if (buf.size() < need) { err = "DSF header cut off"; return false; }
    }
    parse_head(Atom{id, buf.data() + 20, buf.data() + need}, out);
    return true;
}

}  // namespace lg::scen
