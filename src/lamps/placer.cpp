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
#include <unordered_map>
#include <unordered_set>

namespace lg::lamps {

RegionMix region_mix(double lat, double lon) {
    struct Box { double s, n, w, e; RegionMix m; };
    // First match wins: specific areas before the larger ones that contain them.
    static const Box kBoxes[] = {
        {33.0, 35.0, -119.5, -116.5, {0.05f, 0.10f, 0.05f, 0.40f, "Los Angeles (98% LED)"}},
        // NYC's LED programme covered highway lighting too: aerial photos of Queens/Manhattan show white expressways.
        {40.4, 41.0, -74.3, -73.6, {0.08f, 0.04f, 0.05f, 0.25f, "New York City (LED 4000 K programme)"}},
        {41.6, 42.1, -88.0, -87.5, {0.10f, 0.05f, 0.05f, 0.50f, "Chicago (LED programme)"}},
        {24.0, 72.0, -170.0, -52.0, {0.30f, 0.15f, 0.20f, 0.40f, "USA/Canada"}},
        // Aerial photos (2026 survey, ~16 cities): Mexico City and Sao Paulo read mostly white after their LED programmes.
        {19.0, 19.8, -99.5, -98.8, {0.15f, 0.10f, 0.45f, 0.35f, "Mexico City (LED programme)"}},
        {5.0, 24.0, -118.0, -60.0, {0.55f, 0.10f, 0.15f, 0.65f, "Mexico/Central America/Caribbean"}},
        {-24.2, -23.2, -47.2, -46.2, {0.15f, 0.10f, 0.45f, 0.35f, "Sao Paulo (LED programme)"}},
        {-56.0, 13.0, -82.0, -34.0, {0.50f, 0.15f, 0.20f, 0.60f, "South America"}},
        {51.28, 51.70, -0.52, 0.34, {0.05f, 0.40f, 0.05f, 0.12f, "London (boroughs nearly all LED)"}},
        {49.8, 61.0, -11.0, 2.0, {0.15f, 0.40f, 0.05f, 0.20f, "UK/Ireland"}},
        {36.0, 45.8, 6.6, 19.0, {0.20f, 0.20f, 0.10f, 0.40f, "Italy"}},
        {45.5, 55.5, 2.5, 17.0, {0.50f, 0.30f, 0.05f, 0.55f, "Germany/Benelux/Alps"}},
        // Madrid and Paris photos read golden/orange: Iberia keeps a lot of sodium, French LED is mostly warm 3000 K.
        {36.0, 43.0, -10.0, 3.4, {0.60f, 0.25f, 0.00f, 0.65f, "Iberia"}},
        {36.0, 51.5, -10.0, 8.0, {0.50f, 0.40f, 0.00f, 0.55f, "France"}},
        {55.0, 71.5, 4.0, 32.0, {0.25f, 0.35f, 0.05f, 0.40f, "Scandinavia/Baltic"}},
        // Dubai photos: cool-white districts but orange highway and arterial ribbons.
        {22.5, 26.5, 51.0, 56.5, {0.25f, 0.05f, 0.40f, 0.55f, "UAE/Qatar (large LED programmes)"}},
        // Cairo photos: mostly white with orange arterials, far less sodium than the rest of Africa.
        {22.0, 31.7, 25.0, 35.0, {0.35f, 0.05f, 0.35f, 0.55f, "Egypt"}},
        {12.0, 42.0, 34.0, 63.0, {0.40f, 0.05f, 0.30f, 0.55f, "Middle East"}},
        {5.0, 37.0, 63.0, 98.0, {0.25f, 0.05f, 0.55f, 0.50f, "South Asia (national LED programme)"}},
        // Japan: cool-white neighbourhoods but expressways still read as orange sodium ribbons from the air (Tokyo photos).
        {30.0, 46.0, 124.5, 146.0, {0.10f, 0.25f, 0.35f, 0.60f, "Japan/Korea"}},
        // Shanghai photos: strongly golden road network with white districts.
        {18.0, 54.0, 98.0, 135.0, {0.45f, 0.05f, 0.35f, 0.70f, "China"}},
        {35.0, 72.0, 17.0, 180.0, {0.70f, 0.05f, 0.10f, 0.80f, "Eastern Europe/Russia/Central Asia"}},
        {-11.0, 23.0, 92.0, 141.0, {0.45f, 0.05f, 0.30f, 0.60f, "South-East Asia"}},
        // Sydney photos: orange motorways through mixed suburbs.
        {-48.0, -10.0, 112.0, 179.0, {0.30f, 0.25f, 0.05f, 0.65f, "Australia/New Zealand"}},
        {-35.0, 37.5, -18.0, 52.0, {0.70f, 0.05f, 0.10f, 0.80f, "Africa"}},
    };
    for (const Box& b : kBoxes)
        if (lat >= b.s && lat < b.n && lon >= b.w && lon < b.e) return b.m;
    return {0.50f, 0.10f, 0.15f, 0.60f, "elsewhere"};
}

bool rural_roads_dark(double lat, double lon) {
    // Europe, Iceland to the Urals' western edge, Gibraltar to the North Cape (Turkey's European side included).
    return lat >= 35.0 && lat <= 71.5 && lon >= -25.0 && lon <= 40.0;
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

// Side-street lamp technology from a district draw u in [0,1), in the region's proportions.
uint8_t residential_color(const RegionMix& mix, float u) {
    if (u < mix.res_hps) return 0;
    float v = (u - mix.res_hps) / std::max(1e-3f, 1.0f - mix.res_hps) * (1.0f - mix.res_hps);
    return v < mix.res_3000 ? 1 : v < mix.res_3000 + mix.res_cool ? 3 : 2;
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

const char* const kXpLightNames[kNumXpLights] = {
    "", "LPS_street_light", "LPS_street_light2", "LPS_street_light3", "amb_street_light", "amb_street_light2", "amb_street_light3",
    "amb_street_light4", "lantern_street_light", "white_street_light", "MH_street_light1", "MH_street_light2", "Hwy10Deg1_var1",
    "Hwy10Deg1_var2", "Hwy10Deg1_var3", "Hwy20Deg1_var1", "Hwy20Deg1_var2", "Hwy20Deg1_var3", "Rmp10Deg1_var1", "Rmp10Deg1_var2",
    "Rmp20Deg1_var1", "Rmp20Deg1_var2", "Rmp20Deg1_var3", "HwyLPSHighMast", "Hg_area_lt_sml_sp", "area_lt_sml_bb", "area_lt_med_bb",
    "area_lt_lrg_bb", "RoadBridgeDeck_var1"};
int xp_light_id(const char* name) {
    for (int i = 1; i < kNumXpLights; ++i)
        if (!std::strcmp(name, kXpLightNames[i])) return i;
    return 0;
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
            h.x = x; h.y = y; h.z = z; h.ok = true;
            if (!std::strcmp(kw, "LIGHT_NAMED")) h.light = (uint8_t)xp_light_id(name);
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

namespace {
// Built-up test: road length per ~450 m cell. Suburban grids hold 4-6 km of road per cell, villages 2-4,
// open country under 1. Only built-up cells get lamps on unlit roads and house light, so the countryside
// between towns stays dark.
constexpr double kCellDeg = 1.0 / 250.0, kBuiltKm = 2.5;
// Lamps on lit roads where roads between towns are dark: kept within ~900 m of a cell with this much road.
// Lower than kBuiltKm so small villages (1.5-2.5 km of road per cell) and town edges keep their street lamps.
constexpr double kNearBuiltKm = 1.5;
constexpr double kDegLat = 110574.0;  // metres per degree of latitude (mid-latitude average)
inline uint64_t dkey(double lat, double lon) {
    return ((uint64_t)(uint32_t)(int32_t)std::floor(lat / kCellDeg) << 32) | (uint32_t)(int32_t)std::floor(lon / kCellDeg);
}
void add_density(const scen::TileNetworks& tn, std::unordered_map<uint64_t, float>& dens) {
    for (const scen::Chain& c : tn.dsf.chains) {
        if (c.count < 2 || c.def >= tn.defs.size() || !tn.defs[c.def]) continue;
        const scen::RoadType* rt = tn.defs[c.def]->resolve(c.subtype);
        if (!rt || !rt->cars) continue;  // railways, power lines, ship routes: not roads
        const scen::LL* p = &tn.dsf.pts[c.first];
        for (uint32_t i = 1; i < c.count; ++i) {
            double kxm = 111320.0 * std::cos(p[i].lat * 3.14159265358979 / 180.0);
            double km = std::hypot((p[i].lon - p[i - 1].lon) * kxm, (p[i].lat - p[i - 1].lat) * kDegLat) / 1000.0;
            dens[dkey(0.5 * (p[i].lat + p[i - 1].lat), 0.5 * (p[i].lon + p[i - 1].lon))] += (float)km;
        }
    }
}
}  // namespace

float BuiltMap::at(double lat, double lon) const {
    auto it = km.find(dkey(lat, lon));
    return it == km.end() ? 0.0f : it->second;
}
BuiltMap built_map(const std::vector<scen::TileNetworks>& nets) {
    BuiltMap m;
    for (const auto& tn : nets) add_density(tn, m.km);
    return m;
}

void place_lamps(const scen::TileNetworks& tn, const std::function<bool(double, double)>& keep, std::vector<RoadLamp>& out, PlaceStats& st,
                 const std::function<LampHead(const scen::LampRule&)>& head_of, const PlaceOptions& opt, const BuiltMap* built_in) {
    std::vector<double> px, py, cum;
    BuiltMap own;
    if (!built_in) { add_density(tn, own.km); built_in = &own; }
    const BuiltMap& bm = *built_in;
    std::unordered_set<uint64_t> mast_cells;  // junction high masts: at most one group per 800 m cell
    auto built = [&](double lat, double lon) { return bm.at(lat, lon) >= kBuiltKm; };
    // Near a built-up area: for keeping lamps on lit roads where roads between towns are dark. The
    // neighbours fill the sparse cells inside towns (parks, big blocks) and keep the lamps at a town's edge.
    auto near_built = [&](double lat, double lon) {
        if (bm.at(lat, lon) >= 1.0f) return true;  // the road's own cell already has a village's worth
        for (int i = -2; i <= 2; ++i)
            for (int j = -2; j <= 2; ++j)
                if (bm.at(lat + i * kCellDeg, lon + j * kCellDeg) >= kNearBuiltKm) return true;
        return false;
    };
    for (const scen::Chain& c : tn.dsf.chains) {
        if (c.count < 2) continue;
        ++st.chains;
        if (c.def >= tn.defs.size() || !tn.defs[c.def]) continue;
        const scen::RoadType* rt = tn.defs[c.def]->resolve(c.subtype);
        if (!rt) continue;
        const bool lit = !rt->lamps.empty();
        if (!lit && !rt->cars) continue;
        if (lit) ++st.chains_with_rules;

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
        // Lamps between towns: kept or dropped by the options (auto: by region). Inside built-up areas always kept.
        const bool dark = rural_roads_dark(lat0 + py[0] / kDegLat, lon0 + px[0] / kx);
        const bool motorway_ok = opt.motorway > 0 || (opt.motorway < 0 && !dark);
        const bool country_ok = opt.country > 0 || (opt.country < 0 && !dark);
        bool hwy_road = rt->lanes >= 6;
        for (const scen::LampRule& r : rt->lamps) hwy_road |= r.kind == scen::LAMP_HIGHWAY;
        const bool rural_ok = hwy_road ? motorway_ok : country_ok;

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
                    if (keep(lat, lon) && (rural_ok || near_built(lat, lon))) {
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
                        if (head.nlights) L.level |= (uint8_t)(head.lights[hash32(h ^ 0x11A7u) % head.nlights] << 2);  // X-Plane picks a variant per lamp
                        out.push_back(L);
                        ++st.lamps;
                    }
                }
                h = hash32(h + 1);
                s += r.dist_min + (r.dist_max - r.dist_min) * unit(h);
            }
        }

        // --- far traffic and roadside commercial light on lit arterials and highways. From the air these are
        // much of a city's light: freeways read as white/red streams, arterials are dotted with car parks and
        // petrol stations. Far only: up close X-Plane draws its own cars and buildings.
        // Road class for traffic, car parks and junction masts: from X-Plane's lamp models where they tell
        // (highway / primary lamps), else from the lane count, which every road network has (third-party
        // networks such as simHeaven use their own lamp models).
        int top = 0;
        for (const scen::LampRule& r : rt->lamps) top = std::max<int>(top, r.kind);
        if (rt->lanes >= 6) top = scen::LAMP_HIGHWAY;
        else if (rt->lanes >= 4) top = std::max<int>(top, scen::LAMP_PRIMARY);
        const bool hwy = top == scen::LAMP_HIGHWAY;
        size_t seg = 0;
        // Point on the chain at arc length s, pushed `side` metres to the right of travel.
        auto at = [&](double s, double side, double& x, double& y) {
            while (seg + 2 < c.count && cum[seg + 1] < s) ++seg;
            while (seg > 0 && cum[seg] > s) --seg;
            double sl = cum[seg + 1] - cum[seg], t = sl > 1e-6 ? (s - cum[seg]) / sl : 0.0;
            double dx = px[seg + 1] - px[seg], dy = py[seg + 1] - py[seg], dl = std::hypot(dx, dy);
            x = px[seg] + dx * t; y = py[seg] + dy * t;
            if (dl > 1e-6) { x += dy / dl * side; y -= dx / dl * side; }
        };
        auto emit = [&](double x, double y, uint8_t kind, uint8_t color, float head, uint32_t hh, uint8_t far_only = 1) {
            double lat = lat0 + y / kDegLat, lon = lon0 + x / kx;
            if (!keep(lat, lon)) return;
            RoadLamp L{};
            L.lat = lat; L.lon = lon; L.kind = kind; L.color = color; L.head_m = head;
            L.level = (uint8_t)(hh & 3); L.far_only = far_only;
            out.push_back(L);
            ++st.lamps;
        };
        auto is_built = [&](double x, double y) { return built(lat0 + y / kDegLat, lon0 + x / kx); };
        const RegionMix rmix = region_mix(lat0 + py[0] / kDegLat, lon0 + px[0] / kx);
        const double halfw = std::max(3.0, (double)rt->width * 0.5);
        // Unlit roads inside built-up areas: X-Plane's road type has no lamps, but real towns light these
        // streets. Sparse, low side-street lamps, drawn like our other lamps (from X-Plane's lamp range out).
        if (!lit) {
            uint32_t uh = hash32(chain_seed ^ 0x0711u);
            for (double s = 10.0 + unit(uh) * 100.0; s < len; uh = hash32(uh + 1), s += 100.0 + 80.0 * unit(uh)) {
                double x, y;
                uh = hash32(uh + 1);
                at(s, (unit(uh) < 0.5f ? -1.0 : 1.0) * (halfw + 1.0), x, y);
                if (!is_built(x, y) || unit(hash32(uh ^ 0xDEADu)) < kDeadShare) continue;
                uint32_t d = hash2((int32_t)std::floor(x / 2000.0), (int32_t)std::floor(y / 2000.0), 0xD157u + (uint32_t)lat0 * 131u + (uint32_t)lon0);
                emit(x, y, scen::LAMP_RESIDENTIAL, residential_color(rmix, unit(d)), 7.0f, uh, 0);
            }
        }
        // House and window light: porches, yards, lit windows along streets in built-up areas. Warm, dim, and
        // far only (X-Plane's own buildings have lit windows up close). Not along motorways.
        if (!hwy && opt.houses > 0.01f) {
            uint32_t hh = hash32(chain_seed ^ 0x4005Eu);
            const double hk = 1.0 / opt.houses;  // spacing shrinks as the amount grows
            for (double s = unit(hh) * 300.0 * hk; s < len; hh = hash32(hh + 1), s += (300.0 + 350.0 * unit(hh)) * hk) {
                double x, y;
                hh = hash32(hh + 1);
                at(s, (unit(hh) < 0.5f ? -1.0 : 1.0) * (halfw + 10.0 + 15.0 * unit(hash32(hh ^ 0x5u))), x, y);
                if (is_built(x, y)) emit(x, y, kKindHouse, 6, 3.0f, hh);
            }
        }
        // Motorway junctions: high-mast lighting, among the brightest points of a city from the air.
        if (hwy && opt.extras > 0.01f && (motorway_ok || near_built(lat0 + py[0] / kDegLat, lon0 + px[0] / kx))) {
            const int32_t mx = (int32_t)std::floor(px[0] / 800.0), my = (int32_t)std::floor(py[0] / 800.0);
            uint32_t mh = hash2(mx, my, 0x3A57u + (uint32_t)lat0 * 131u + (uint32_t)lon0);
            if (unit(mh) < 0.25f * opt.extras && mast_cells.insert(((uint64_t)(uint32_t)mx << 32) | (uint32_t)my).second) {
                const uint8_t color = unit(hash32(mh ^ 0xC1u)) < rmix.hwy_hps ? 0 : 2;
                for (int k = 0; k < 3; ++k) {
                    uint32_t kh = hash32(mh + 0x200u + (uint32_t)k);
                    emit(px[0] + (unit(kh) - 0.5) * 60.0, py[0] + (unit(hash32(kh)) - 0.5) * 60.0, kKindMast, color, 25.0f, kh);
                }
            }
        }
        if (top < scen::LAMP_PRIMARY) continue;
        // Traffic: one carriageway of headlights, the other of tail lights; busy and quiet stretches (~3 km).
        const double tk = 1.0 / std::max(1.0f, opt.traffic);  // above normal: tighter gaps too
        const double half = hwy ? 6.0 : 4.0, gmin = (hwy ? 70.0 : 150.0) * tk, gmax = (hwy ? 180.0 : 400.0) * tk;
        for (int side = 0; side < 2 && opt.traffic > 0.01f; ++side) {
            uint32_t th = hash32(chain_seed ^ (0x7AFF1Cu + (uint32_t)side * 0x9E3779B1u));  // own seed per side: no bias
            seg = 0;
            for (double s = unit(th) * gmax; s < len; th = hash32(th + 1), s += gmin + (gmax - gmin) * unit(th)) {
                double x, y;
                at(s, side ? -half : half, x, y);
                th = hash32(th + 1);
                float busy = 0.35f + 0.65f * value_noise(x / 3000.0, y / 3000.0, 0x7A11u);
                if (!hwy && !rural_ok && !is_built(x, y)) busy *= 0.2f;  // dark country roads: the odd car only
                if (unit(th) > busy * std::min(1.0f, opt.traffic)) continue;
                emit(x, y, side ? kKindTaillights : kKindHeadlights, side ? 5 : 4, 1.0f, th);
            }
        }
        // Commercial lots along arterials: a cluster of floodlights set back from the road, in the region's
        // lamp mix (mostly LED, some sodium), more of them where the noise says the strip is busy.
        if (hwy || opt.extras <= 0.01f) continue;
        const RegionMix& mix = rmix;
        uint32_t ch = hash32(chain_seed ^ 0xC0AA5u);
        seg = 0;
        for (double s = 200.0; s < len; s += 450.0) {
            double x, y;
            ch = hash32(ch + 1);
            const double set = (unit(ch) < 0.5f ? -1.0 : 1.0) * (30.0 + 35.0 * unit(hash32(ch ^ 0x51u)));
            at(s, set, x, y);
            ch = hash32(ch + 1);
            if (unit(ch) > 0.25f * opt.extras * (0.4f + value_noise(x / 1500.0, y / 1500.0, 0x10A7u))) continue;
            const uint8_t color = unit(hash32(ch ^ 0xC01u)) < mix.res_hps ? 0 : unit(hash32(ch ^ 0xC02u)) < 0.4f ? 3 : 2;
            const int n = 3 + (int)(hash32(ch ^ 0x77u) % 5);
            for (int k = 0; k < n; ++k) {
                uint32_t kh = hash32(ch + 0x100u + (uint32_t)k);
                emit(x + (unit(kh) - 0.5) * 45.0, y + (unit(hash32(kh)) - 0.5) * 45.0, kKindLot, color, 9.0f, kh);
            }
        }
    }
}

FilterStats filter_lamps(std::vector<RoadLamp>& out, size_t from, int lat, int lon, const TileMasks& m) {
    FilterStats fs;
    if (from >= out.size()) return fs;
    if (m.no_base_mesh) {  // ocean tile: only overlays (ship routes, sea lanes) put roads here
        fs.water = out.size() - from;
        out.resize(from);
        return fs;
    }
    const bool apt = m.airport.size() == size_t(kMaskN) * kMaskN;
    size_t w = from;
    for (size_t r = from; r < out.size(); ++r) {
        const RoadLamp& l = out[r];
        if (apt) {
            int i = (int)std::floor((l.lon - lon) * kMaskN), j = (int)std::floor((l.lat - lat) * kMaskN);
            if (i >= 0 && j >= 0 && i < kMaskN && j < kMaskN && m.airport[size_t(j) * kMaskN + i]) { ++fs.airport; continue; }
        }
        uint8_t wc = m.water.at(l.lat, l.lon);
        if (wc == 2 || (wc == 1 && (l.kind == kKindHouse || l.kind == kKindLot || l.kind == kKindMast))) { ++fs.water; continue; }
        out[w++] = l;
    }
    out.resize(w);
    return fs;
}

size_t filter_zones(std::vector<RoadLamp>& out, size_t from, const std::vector<OffZone>& zones) {
    if (zones.empty() || from >= out.size()) return 0;
    size_t w = from;
    for (size_t r = from; r < out.size(); ++r) {
        const RoadLamp& l = out[r];
        bool in = false;
        for (const auto& z : zones) {
            double dx = (l.lon - z.lon) * 111320.0 * std::cos(0.5 * (l.lat + z.lat) * 0.017453292519943295), dy = (l.lat - z.lat) * 110574.0;
            if (dx * dx + dy * dy < z.r_m * z.r_m) { in = true; break; }
        }
        if (!in) out[w++] = l;
    }
    size_t n = out.size() - w;
    out.resize(w);
    return n;
}

}  // namespace lg::lamps
