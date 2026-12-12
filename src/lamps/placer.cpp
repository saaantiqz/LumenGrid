// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "lamps/placer.h"

#include <cstdio>
#include <cstring>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>

namespace lg::lamps {

RegionMix region_mix(double lat, double lon) {
    struct Box { double s, n, w, e; RegionMix m; };
    // First match wins: specific areas before the larger ones that contain them.
    static const Box kBoxes[] = {
        {33.0, 35.0, -119.5, -116.5, {0.05f, 0.10f, 0.05f, 0.40f, "Los Angeles (98% LED)"}},
        {40.4, 41.0, -74.3, -73.6, {0.08f, 0.04f, 0.05f, 0.50f, "New York City (LED 4000 K programme)"}},
        {41.6, 42.1, -88.0, -87.5, {0.10f, 0.05f, 0.05f, 0.50f, "Chicago (LED programme)"}},
        {24.0, 72.0, -170.0, -52.0, {0.30f, 0.15f, 0.20f, 0.40f, "USA/Canada"}},
        {5.0, 24.0, -118.0, -60.0, {0.55f, 0.10f, 0.15f, 0.65f, "Mexico/Central America/Caribbean"}},
        {-56.0, 13.0, -82.0, -34.0, {0.50f, 0.15f, 0.20f, 0.60f, "South America"}},
        {51.28, 51.70, -0.52, 0.34, {0.05f, 0.40f, 0.05f, 0.12f, "London (boroughs nearly all LED)"}},
        {49.8, 61.0, -11.0, 2.0, {0.15f, 0.40f, 0.05f, 0.20f, "UK/Ireland"}},
        {36.0, 45.8, 6.6, 19.0, {0.20f, 0.20f, 0.10f, 0.40f, "Italy"}},
        {45.5, 55.5, 2.5, 17.0, {0.50f, 0.30f, 0.05f, 0.55f, "Germany/Benelux/Alps"}},
        {36.0, 51.5, -10.0, 8.0, {0.45f, 0.40f, 0.00f, 0.50f, "France/Iberia"}},
        {55.0, 71.5, 4.0, 32.0, {0.25f, 0.35f, 0.05f, 0.40f, "Scandinavia/Baltic"}},
        {22.5, 26.5, 51.0, 56.5, {0.15f, 0.05f, 0.40f, 0.30f, "UAE/Qatar (large LED programmes)"}},
        {12.0, 42.0, 34.0, 63.0, {0.40f, 0.05f, 0.30f, 0.55f, "Middle East"}},
        {5.0, 37.0, 63.0, 98.0, {0.25f, 0.05f, 0.55f, 0.50f, "South Asia (national LED programme)"}},
        {30.0, 46.0, 124.5, 146.0, {0.10f, 0.25f, 0.35f, 0.40f, "Japan/Korea"}},
        {18.0, 54.0, 98.0, 135.0, {0.35f, 0.05f, 0.40f, 0.60f, "China"}},
        {35.0, 72.0, 17.0, 180.0, {0.70f, 0.05f, 0.10f, 0.80f, "Eastern Europe/Russia/Central Asia"}},
        {-11.0, 23.0, 92.0, 141.0, {0.45f, 0.05f, 0.30f, 0.60f, "South-East Asia"}},
        {-48.0, -10.0, 112.0, 179.0, {0.30f, 0.25f, 0.05f, 0.50f, "Australia/New Zealand"}},
        {-35.0, 37.5, -18.0, 52.0, {0.70f, 0.05f, 0.10f, 0.80f, "Africa"}},
    };
    for (const Box& b : kBoxes)
        if (lat >= b.s && lat < b.n && lon >= b.w && lon < b.e) return b.m;
    return {0.50f, 0.10f, 0.15f, 0.60f, "elsewhere"};
}

NightPolicy night_policy(double lat, double lon) {
    struct Box { double s, n, w, e; NightPolicy p; };
    static const Box kBoxes[] = {
        {49.8, 61.0, -11.0, 2.0, {0.15f, 0.50f}},     // UK/Ireland
        {41.0, 51.2, -5.5, 8.3, {0.35f, 0.20f}},      // France
        {45.5, 55.5, 2.5, 17.0, {0.15f, 0.30f}},      // Germany/Benelux/Alps
        {55.0, 71.5, 4.0, 32.0, {0.05f, 0.35f}},      // Scandinavia/Baltic
        {-48.0, -10.0, 112.0, 179.0, {0.0f, 0.10f}},  // Australia/New Zealand
    };
    for (const Box& b : kBoxes)
        if (lat >= b.s && lat < b.n && lon >= b.w && lon < b.e) return b.p;
    return {0.0f, 0.0f};
}

namespace {

inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}
inline uint32_t hash2(int32_t a, int32_t b, uint32_t seed) { return hash32((uint32_t)a * 0x9E3779B1u ^ hash32((uint32_t)b + seed)); }
inline float unit(uint32_t h) { return (h >> 8) * (1.0f / 16777216.0f); }
constexpr float kDeadShare = 0.015f;  // lamps out of order at any time (failed lamps awaiting repair)

float value_noise(double x, double y, uint32_t seed) {
    double fx = std::floor(x), fy = std::floor(y);
    int32_t ix = (int32_t)fx, iy = (int32_t)fy;
    double tx = x - fx, ty = y - fy;
    tx = tx * tx * (3 - 2 * tx);
    ty = ty * ty * (3 - 2 * ty);
    float a = unit(hash2(ix, iy, seed)), b = unit(hash2(ix + 1, iy, seed));
    float c = unit(hash2(ix, iy + 1, seed)), d = unit(hash2(ix + 1, iy + 1, seed));
    return (float)((a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty);
}

float raw_noise(double x, double y, const float prd[4], const float amp[4]) {
    double sum = 0, w = 0;
    for (int i = 0; i < 4; ++i) {
        if (prd[i] <= 0 || amp[i] <= 0) continue;
        sum += amp[i] * value_noise(x / prd[i], y / prd[i], 0x51u + i * 7919u);
        w += amp[i];
    }
    return w > 0 ? (float)(sum / w) : 0.5f;
}

// Empirical CDF of raw_noise for one amplitude signature, so the output is uniform on [0,1].
struct Cdf { std::array<float, 257> edge; };
std::mutex g_cdf_mu;
std::map<std::array<float, 8>, Cdf> g_cdf;

const Cdf& cdf_for(const float prd[4], const float amp[4]) {
    std::array<float, 8> key{};
    for (int i = 0; i < 4; ++i) { key[i] = prd[i]; key[4 + i] = amp[i]; }
    std::lock_guard<std::mutex> lk(g_cdf_mu);
    auto it = g_cdf.find(key);
    if (it != g_cdf.end()) return it->second;
    std::vector<float> s;
    s.reserve(20000);
    for (int i = 0; i < 20000; ++i) s.push_back(raw_noise(unit(hash32(i * 2 + 1)) * 50000.0, unit(hash32(i * 2 + 2)) * 50000.0, prd, amp));
    std::sort(s.begin(), s.end());
    Cdf c;
    for (int k = 0; k <= 256; ++k) c.edge[k] = s[std::min<size_t>(s.size() - 1, (size_t)k * (s.size() - 1) / 256)];
    return g_cdf.emplace(key, c).first->second;
}

}  // namespace

float freq_noise(double x, double y, const float prd[4], const float amp[4]) {
    float v = raw_noise(x, y, prd, amp);
    const Cdf& c = cdf_for(prd, amp);
    auto it = std::upper_bound(c.edge.begin(), c.edge.end(), v);
    int k = (int)(it - c.edge.begin()) - 1;
    if (k < 0) return 0.0f;
    if (k >= 256) return 1.0f;
    float lo = c.edge[k], hi = c.edge[k + 1];
    float f = hi > lo ? (v - lo) / (hi - lo) : 0.5f;
    return (k + f) / 256.0f;
}

LampHead read_lamp_head(const std::string& obj_path) {
    LampHead h;
    FILE* f = std::fopen(obj_path.c_str(), "rb");
    if (!f) return h;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char kw[32], name[128];
        float x, y, z;
        if (std::sscanf(line, " %31s %127s %f %f %f", kw, name, &x, &y, &z) == 5 &&
            (!std::strcmp(kw, "LIGHT_NAMED") || !std::strcmp(kw, "LIGHT_PARAM") || !std::strcmp(kw, "LIGHT_CUSTOM"))) {
            h = {x, y, z, true};
            break;
        }
    }
    std::fclose(f);
    return h;
}

void head_offset(const LampHead& h, double fe, double fn, float angle_deg, double& de, double& dn) {
    // Road direction f and its right r; the model's forward turns clockwise (towards r) by the angle.
    double re = fn, rn = -fe;
    double a = angle_deg * 3.14159265358979 / 180.0, c = std::cos(a), s = std::sin(a);
    double f2e = fe * c + re * s, f2n = fn * c + rn * s;    // model forward (-z)
    double r2e = re * c - fe * s, r2n = rn * c - fn * s;    // model right (+x)
    de = f2e * -h.z + r2e * h.x;
    dn = f2n * -h.z + r2n * h.x;
}

void place_lamps(const scen::TileNetworks& tn, const std::function<bool(double, double)>& keep, std::vector<RoadLamp>& out, PlaceStats& st,
                 const std::function<LampHead(const scen::LampRule&)>& head_of) {
    constexpr double kDegLat = 110574.0;  // metres per degree of latitude (mid-latitude average)
    std::vector<double> px, py, cum;
    for (const scen::Chain& c : tn.dsf.chains) {
        if (c.count < 2) continue;
        ++st.chains;
        if (c.def >= tn.defs.size() || !tn.defs[c.def]) continue;
        const scen::RoadType* rt = tn.defs[c.def]->resolve(c.subtype);
        if (!rt || rt->lamps.empty()) continue;
        ++st.chains_with_rules;

        const scen::LL* p = &tn.dsf.pts[c.first];
        // Local metres: x east, y north, from a fixed per-degree origin so the noise field is continuous.
        const double lat0 = std::floor(p[0].lat), lon0 = std::floor(p[0].lon);
        const double kx = 111320.0 * std::cos((p[0].lat) * 3.14159265358979 / 180.0);
        px.resize(c.count); py.resize(c.count); cum.resize(c.count);
        for (uint32_t i = 0; i < c.count; ++i) {
            px[i] = (p[i].lon - lon0) * kx;
            py[i] = (p[i].lat - lat0) * kDegLat;
            cum[i] = i ? cum[i - 1] + std::hypot(px[i] - px[i - 1], py[i] - py[i - 1]) : 0.0;
        }
        const double len = cum.back();
        st.road_km += len / 1000.0;
        const uint32_t chain_seed = hash2((int32_t)std::lround(px[0] * 8), (int32_t)std::lround(py[0] * 8), c.subtype);

        for (size_t ri = 0; ri < rt->lamps.size(); ++ri) {
            const scen::LampRule& r = rt->lamps[ri];
            const LampHead head = head_of ? head_of(r) : LampHead{};
            uint32_t h = hash32(chain_seed + (uint32_t)ri * 0x2545F491u);
            double s = r.off_start;
            size_t seg = 0;
            while (s <= len - r.off_end) {
                while (seg + 2 < c.count && cum[seg + 1] < s) ++seg;
                double sl = cum[seg + 1] - cum[seg];
                double t = sl > 1e-6 ? (s - cum[seg]) / sl : 0.0;
                double dx = px[seg + 1] - px[seg], dy = py[seg + 1] - py[seg];
                double dl = std::hypot(dx, dy);
                double x = px[seg] + dx * t, y = py[seg] + dy * t;
                if (dl > 1e-6) {  // right-hand normal of the travel direction
                    x += dy / dl * r.lateral;
                    y += -dx / dl * r.lateral;
                }
                double hx = 0, hy = 0;  // the light hangs out from the pole on the lamp's arm
                if (head.ok && dl > 1e-6) head_offset(head, dx / dl, dy / dl, r.angle, hx, hy);
                ++st.candidates;
                float n = freq_noise(x, y, r.prd, r.amp);
                if (n >= r.freq_lo && n < r.freq_hi) {
                    double lat = lat0 + (y + hy) / kDegLat, lon = lon0 + (x + hx) / kx;
                    if (keep(lat, lon)) {
                        RoadLamp L{};
                        L.lat = lat;
                        L.lon = lon;
                        L.kind = (uint8_t)r.kind;
                        L.head_m = head.ok ? head.y : r.kind == scen::LAMP_HIGHWAY ? 12.5f : r.kind == scen::LAMP_PRIMARY ? 10.0f : 8.5f;
                        // Lamp technology by ~2 km district (cities converted in batches, so it comes in patches),
                        // in the region's proportions; per-lamp brightness spread; a few lamps are out.
                        uint32_t d = hash2((int32_t)std::floor(x / 2000.0), (int32_t)std::floor(y / 2000.0), 0xD157u + (uint32_t)lat0 * 131u + (uint32_t)lon0);
                        float u = unit(d);
                        const RegionMix mix = region_mix(lat, lon);
                        // Highways keep sodium longest, arterials sit between highways and side streets (cities
                        // convert residential streets first): the orange arterial grid over white neighbourhoods.
                        if (r.kind == scen::LAMP_HIGHWAY) L.color = u < mix.hwy_hps ? 0 : 2;
                        else {
                            float hps = r.kind == scen::LAMP_PRIMARY ? 0.4f * mix.res_hps + 0.6f * mix.hwy_hps : mix.res_hps;
                            float v = (u - hps) / std::max(1e-3f, 1.0f - hps) * (1.0f - mix.res_hps);  // LED split as in the region
                            L.color = u < hps ? 0 : v < mix.res_3000 ? 1 : v < mix.res_3000 + mix.res_cool ? 3 : 2;
                        }
                        if (unit(hash32(h ^ 0x5DEECE66u)) < kDeadShare) { h = hash32(h + 1); s += r.dist_min + (r.dist_max - r.dist_min) * unit(h); continue; }
                        L.level = (uint8_t)(hash32(h ^ (uint32_t)std::lround(s * 4)) & 3);
                        out.push_back(L);
                        ++st.lamps;
                    }
                }
                h = hash32(h + 1);
                s += r.dist_min + (r.dist_max - r.dist_min) * unit(h);
            }
        }
    }
}

}  // namespace lg::lamps
