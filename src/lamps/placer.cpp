// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "lamps/placer.h"

#include "lamps/streets.h"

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
    // 1.2: LED shares from published counts (docs/05 section 4); boxes without a source keep 1.1.1's values.
    static const Box kBoxes[] = {
        // LA: 98 % LED (city), County streets 2700 K. Photos from window seats 2024-26: about a third of the boulevards still orange.
        {33.0, 35.0, -119.5, -116.5, {0.05f, 0.05f, 0.05f, 0.52f, "Los Angeles (98% LED)", 0.20f}},
        // NYC's LED programme covered highway lighting too: aerial photos of Queens/Manhattan show white expressways.
        {40.4, 41.0, -74.3, -73.6, {0.08f, 0.04f, 0.05f, 0.25f, "New York City (LED 4000 K programme)"}},
        {41.6, 42.1, -88.0, -87.5, {0.10f, 0.05f, 0.05f, 0.50f, "Chicago (LED programme)"}},
        // Montreal: all 132,000 lamps replaced, 3000 K.
        {45.35, 45.75, -74.05, -73.45, {0.02f, 0.95f, 0.00f, 0.30f, "Montreal (all LED, 3000 K)"}},
        // US street lighting 48.6 % LED in 2018, > 92 % forecast for 2025 (DOE): ~80 % on side streets by 2026.
        {24.0, 72.0, -170.0, -52.0, {0.20f, 0.15f, 0.20f, 0.40f, "USA/Canada"}},
        // Aerial photos (2026 survey, ~16 cities): Mexico City and Sao Paulo read mostly white after their LED programmes.
        {19.0, 19.8, -99.5, -98.8, {0.15f, 0.10f, 0.45f, 0.35f, "Mexico City (LED programme)"}},
        {5.0, 24.0, -118.0, -60.0, {0.55f, 0.10f, 0.15f, 0.65f, "Mexico/Central America/Caribbean"}},
        {-24.2, -23.2, -47.2, -46.2, {0.15f, 0.10f, 0.45f, 0.35f, "Sao Paulo (LED programme)"}},
        // Buenos Aires: 100 % LED since 2019.
        {-34.75, -34.50, -58.55, -58.33, {0.02f, 0.05f, 0.30f, 0.10f, "Buenos Aires (all LED)"}},
        // Brazil: 9.06 M of ~24 M points LED (EPE 2026, ~40-45 %).
        {-56.0, 13.0, -82.0, -34.0, {0.55f, 0.05f, 0.25f, 0.65f, "South America"}},
        {51.28, 51.70, -0.52, 0.34, {0.05f, 0.40f, 0.05f, 0.12f, "London (boroughs nearly all LED)", 0, 0.5f}},
        // UK: 55 % LED in 2020 (UKRLG), many counties 100 % since; National Highways 26 %.
        {49.8, 61.0, -11.0, 2.0, {0.20f, 0.35f, 0.05f, 0.55f, "UK/Ireland", 0, 0.5f}},
        // Italy: 65 % of ~10 M points LED (ASSIL / Politecnico di Milano).
        {36.0, 45.8, 6.6, 19.0, {0.30f, 0.25f, 0.05f, 0.45f, "Italy", 0, 0.5f}},
        // Wallonia and the Netherlands sit in this box too (rijkswegen 32-45 % LED).
        {45.5, 55.5, 2.5, 17.0, {0.50f, 0.30f, 0.05f, 0.55f, "Germany/Benelux/Alps", 0, 0.5f}},
        // Spain: ~6 of 8.8 M points not modernised (MITECO 2024): ~35 % LED.
        {36.0, 43.0, -10.0, 3.4, {0.65f, 0.15f, 0.00f, 0.70f, "Iberia", 0, 0.5f}},
        // France: no LED count found; colour capped at 3000 K (2700 K in protected areas) since the 2018 order.
        {36.0, 51.5, -10.0, 8.0, {0.50f, 0.30f, 0.00f, 0.55f, "France", 0.15f, 0.5f}},
        {55.0, 71.5, 4.0, 32.0, {0.25f, 0.35f, 0.05f, 0.40f, "Scandinavia/Baltic", 0, 0.5f}},
        // Moscow: over 61 % LED (2026).
        {55.45, 56.05, 37.25, 38.0, {0.40f, 0.05f, 0.20f, 0.45f, "Moscow (LED programme)"}},
        // Dubai: project-level swaps only (tunnels, a few main roads): cool-white districts, orange highway ribbons.
        {22.5, 26.5, 51.0, 56.5, {0.45f, 0.05f, 0.30f, 0.60f, "UAE/Qatar"}},
        // Cairo: 2.7 M LED installed (2021), residents ask for the "yellow" light back: cold white.
        {22.0, 31.7, 25.0, 35.0, {0.35f, 0.05f, 0.40f, 0.55f, "Egypt"}},
        // Saudi Arabia: all to be replaced, Riyadh 74,000 of 290,000+ under contract.
        {12.0, 42.0, 34.0, 63.0, {0.55f, 0.05f, 0.25f, 0.65f, "Middle East"}},
        {5.0, 37.0, 63.0, 98.0, {0.25f, 0.05f, 0.55f, 0.50f, "South Asia (national LED programme)"}},
        // Singapore: over 99 % of ~110,000 lamps LED (2023).
        {1.15, 1.48, 103.6, 104.1, {0.01f, 0.05f, 0.25f, 0.01f, "Singapore (all LED)"}},
        // South Korea: Seoul districts ~90 % LED.
        {33.0, 38.7, 124.5, 129.6, {0.15f, 0.05f, 0.35f, 0.40f, "South Korea"}},
        // Japan: road lights 41-44 % LED (MLIT FY2022), expressways 36 %; side streets are security lights (cool LED).
        {30.0, 46.0, 128.5, 146.0, {0.10f, 0.05f, 0.55f, 0.60f, "Japan", 0, 0.5f}},
        // Shanghai photos: strongly golden road network with white districts.
        {18.0, 54.0, 98.0, 135.0, {0.45f, 0.05f, 0.35f, 0.70f, "China"}},
        {35.0, 72.0, 17.0, 180.0, {0.70f, 0.05f, 0.10f, 0.80f, "Eastern Europe/Russia/Central Asia", 0, 0.7f}},
        {-11.0, 23.0, 92.0, 141.0, {0.45f, 0.05f, 0.30f, 0.60f, "South-East Asia"}},
        // Australia: SA Power Networks ~40 % LED, Ausgrid 190,000 converted, LED now standard.
        {-48.0, -10.0, 112.0, 179.0, {0.30f, 0.25f, 0.05f, 0.55f, "Australia/New Zealand"}},
        {-35.0, 37.5, -18.0, 52.0, {0.70f, 0.05f, 0.10f, 0.80f, "Africa", 0, 0.7f}},
    };
    for (const Box& b : kBoxes)
        if (lat >= b.s && lat < b.n && lon >= b.w && lon < b.e) return b.m;
    return {0.50f, 0.10f, 0.15f, 0.60f, "elsewhere"};
}

bool rural_roads_dark(double lat, double lon) {
    // Europe, Iceland to the Urals' western edge, Gibraltar to the North Cape (Turkey's European side included):
    // rural roads generally unlit except motorways near junctions (CEDR).
    if (lat >= 35.0 && lat <= 71.5 && lon >= -25.0 && lon <= 40.0) return true;
    // USA/Canada (1.2): road lighting by warrant (FHWA): rural interstates and country roads unlit, interchanges
    // lit. Junction masts are kept; towns keep their lit roads.
    return lat >= 24.0 && lat < 72.0 && lon >= -170.0 && lon < -52.0;
}

namespace {
struct City { double lat, lon, r_km; };
bool in_city(const City* list, size_t n, double lat, double lon) {
    for (size_t i = 0; i < n; ++i) {
        const double dn = (lat - list[i].lat) * 111.2;
        if (dn * dn >= list[i].r_km * list[i].r_km) continue;
        const double de = (lon - list[i].lon) * 111.2 * std::cos(lat * 0.0174533);
        if (dn * dn + de * de < list[i].r_km * list[i].r_km) return true;
    }
    return false;
}
// Big cities keep their streets lit all night (Paris, Lyon, London, Leipzig, Dresden do not switch off).
const City kLitCities[] = {
    {51.507, -0.128, 22}, {52.486, -1.890, 12}, {53.480, -2.242, 12}, {53.800, -1.549, 9}, {55.864, -4.252, 10}, {53.408, -2.991, 9},
    {55.953, -3.188, 7}, {51.455, -2.588, 8}, {53.381, -1.470, 8}, {54.978, -1.618, 8}, {51.481, -3.179, 7}, {54.597, -5.930, 7},
    {53.350, -6.260, 10}, {48.857, 2.352, 18}, {45.764, 4.836, 10}, {43.296, 5.370, 10}, {43.605, 1.444, 8}, {43.710, 7.262, 7},
    {47.218, -1.554, 7}, {48.573, 7.752, 6}, {43.611, 3.877, 6}, {44.838, -0.579, 7}, {50.629, 3.057, 8}, {48.117, -1.678, 6},
    {52.520, 13.405, 18}, {53.551, 9.994, 14}, {48.135, 11.582, 12}, {50.938, 6.960, 10}, {50.111, 8.682, 9}, {48.776, 9.183, 8},
    {51.228, 6.773, 8}, {51.340, 12.375, 8}, {51.514, 7.466, 8}, {51.456, 7.012, 8}, {53.079, 8.802, 7}, {51.050, 13.738, 8},
    {52.375, 9.732, 8}, {49.452, 11.077, 7}, {52.370, 4.895, 9}, {51.924, 4.478, 8}, {52.070, 4.300, 7}, {50.850, 4.352, 9},
    {51.219, 4.402, 7}, {48.208, 16.373, 11}, {47.377, 8.540, 6},
};
// Historic centres with heritage lanterns (Paris: 12,000 "style" candelabra of 65,000).
const City kHeritage[] = {
    {48.857, 2.347, 4.5}, {51.507, -0.125, 3.0}, {41.898, 12.476, 2.5}, {50.087, 14.421, 2.0}, {48.208, 16.372, 2.0}, {52.372, 4.893, 2.0},
    {50.846, 4.352, 1.5}, {51.209, 3.225, 1.2}, {45.437, 12.333, 2.0}, {43.771, 11.256, 1.5}, {41.383, 2.177, 1.5}, {38.711, -9.137, 1.5},
    {50.061, 19.937, 1.2}, {47.497, 19.045, 2.0}, {55.950, -3.190, 1.5}, {48.137, 11.575, 1.5}, {37.389, -5.990, 1.5}, {40.415, -3.707, 1.5},
    {55.678, 12.574, 1.5}, {59.325, 18.071, 1.0}, {59.437, 24.745, 0.8}, {56.949, 24.106, 0.8}, {42.641, 18.110, 0.6}, {47.800, 13.045, 0.8},
    {48.582, 7.750, 1.0}, {45.762, 4.828, 1.2}, {44.841, -0.574, 1.2}, {49.410, 8.705, 0.8}, {51.381, -2.359, 0.8}, {53.959, -1.081, 0.8},
    {42.358, -71.067, 0.8}, {39.949, -75.146, 0.8}, {46.812, -71.207, 0.8}, {29.958, -90.065, 0.8}, {32.777, -79.931, 0.8},
    {32.078, -81.091, 0.8}, {45.507, -73.554, 0.7}, {41.006, 28.976, 1.0}, {19.433, -99.133, 1.2}, {50.938, 6.958, 1.0},
};
}  // namespace

bool heritage_centre(double lat, double lon) { return in_city(kHeritage, sizeof kHeritage / sizeof kHeritage[0], lat, lon); }

NightPolicy night_policy(double lat, double lon) {
    struct Box { double s, n, w, e; NightPolicy p; };
    static const Box kBoxes[] = {
        // UK counties: Warwickshire 63 % part-night, North Yorkshire ~60 % off midnight-5 am, Somerset off or -50 %.
        {49.8, 61.0, -11.0, 2.0, {0.35f, 0.50f}},
        // Wallonia: motorway lights off 22-05 since 2022, interchanges lit (Brussels Times). Rough borders.
        {50.40, 50.75, 3.35, 4.90, {0.15f, 0.30f, 0.5f, 0.8f}},
        {50.10, 50.40, 4.00, 4.90, {0.15f, 0.30f, 0.5f, 0.8f}},
        {49.50, 50.75, 4.90, 6.45, {0.15f, 0.30f, 0.5f, 0.8f}},
        // Netherlands: motorways dimmed 23-05 where busy, otherwise off (SWOV).
        {51.25, 53.60, 3.30, 6.00, {0.10f, 0.30f, 0.5f, 0.5f}},
        {51.80, 53.60, 6.00, 7.20, {0.10f, 0.30f, 0.5f, 0.5f}},
        // France: 35 % of all communes switch off completely at night (SDES 2025), 73 % fully or partly (Cerema).
        {42.3, 49.5, -5.5, 7.6, {0.45f, 0.20f}},
        {49.5, 50.75, -5.5, 4.2, {0.45f, 0.20f}},
        {50.75, 51.1, -5.5, 2.6, {0.45f, 0.20f}},
        // Germany/Alps: town examples only (Weimar -50 %): every other lamp in a few districts.
        {45.5, 55.5, 2.5, 17.0, {0.15f, 0.30f, 0.5f}},
        {55.0, 71.5, 4.0, 32.0, {0.05f, 0.35f}},      // Scandinavia/Baltic (1.1.1 estimate, not sourced)
        {-48.0, -10.0, 112.0, 179.0, {0.0f, 0.10f}},  // Australia/New Zealand (1.1.1 estimate, not sourced)
    };
    for (const Box& b : kBoxes)
        if (lat >= b.s && lat < b.n && lon >= b.w && lon < b.e) {
            NightPolicy p = b.p;
            if (p.off > 0 && in_city(kLitCities, sizeof kLitCities / sizeof kLitCities[0], lat, lon)) p.off = 0;
            return p;
        }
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
    return v < mix.res_2700 ? kColor2700 : (v -= mix.res_2700) < mix.res_3000 ? 1 : v < mix.res_3000 + mix.res_cool ? 3 : 2;
}

}  // namespace

static float freq_noise(double x, double y, const float prd[4], const float amp[4], const Cdf& c) {
    float v = raw_noise(x, y, prd, amp);
    auto it = std::upper_bound(c.edge.begin(), c.edge.end(), v);
    int k = (int)(it - c.edge.begin()) - 1;
    if (k < 0) return 0.0f;
    if (k >= 256) return 1.0f;
    float lo = c.edge[k], hi = c.edge[k + 1];
    float f = hi > lo ? (v - lo) / (hi - lo) : 0.5f;
    return (k + f) / 256.0f;
}
float freq_noise(double x, double y, const float prd[4], const float amp[4]) { return freq_noise(x, y, prd, amp, cdf_for(prd, amp)); }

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
void add_density(const scen::TileNetworks& tn, BuiltMap& dens) {
    for (const scen::Chain& c : tn.dsf.chains) {
        if (c.count < 2 || c.def >= tn.defs.size() || !tn.defs[c.def]) continue;
        const scen::RoadType* rt = tn.defs[c.def]->resolve(c.subtype);
        if (!rt || !rt->cars) continue;  // railways, power lines, ship routes: not roads
        const scen::LL* p = &tn.dsf.pts[c.first];
        for (uint32_t i = 1; i < c.count; ++i) {
            double kxm = 111320.0 * std::cos(p[i].lat * 3.14159265358979 / 180.0);
            double km = std::hypot((p[i].lon - p[i - 1].lon) * kxm, (p[i].lat - p[i - 1].lat) * kDegLat) / 1000.0;
            dens.add(0.5 * (p[i].lat + p[i - 1].lat), 0.5 * (p[i].lon + p[i - 1].lon), (float)km);
        }
    }
}
}  // namespace

float BuiltMap::at(double lat, double lon) const {
    return squares_.empty() ? 0.0f : squares_[find(dkey(lat, lon))].km;
}
size_t BuiltMap::find(uint64_t key) const {
    const size_t mask = squares_.size() - 1;
    size_t i = (size_t)((key * 0x9E3779B97F4A7C15ull) >> 32) & mask;
    while (squares_[i].key != key && squares_[i].key != ~0ull) i = (i + 1) & mask;
    return i;
}
void BuiltMap::add(double lat, double lon, float km) {
    if (used_ * 2 >= squares_.size()) {
        std::vector<Square> old(std::max<size_t>(1024, squares_.size() * 2));
        old.swap(squares_);
        for (const Square& s : old) if (s.key != ~0ull) squares_[find(s.key)] = s;
    }
    const uint64_t key = dkey(lat, lon);
    Square& s = squares_[find(key)];
    if (s.key != key) { s.key = key; ++used_; }
    s.km += km;
}
BuiltMap built_map(const std::vector<scen::TileNetworks>& nets) {
    BuiltMap m;
    for (const auto& tn : nets) add_density(tn, m);
    return m;
}

// Which kind of lamp stands here, as a number from 0 to 1 to be read against the region's mix. Cities convert in batches, so it comes in
// patches: about 2 km for side streets, 7 km for main roads, which keep one colour for many blocks. But never a clean patch: four in ten
// were swapped at some other time. A main road keeps its colour as far as it goes in one direction (its line: every 300 m across). (Until 2.0 every 2 km square had one colour: orange tiles, in no photo; window seats over Los Angeles 2024-26.)
static float lamp_tech(double x, double y, double dx, double dy, uint32_t salt, bool main_road, uint32_t lamp) {
    const uint32_t own = hash32(lamp ^ 0x7EC4u);
    if (unit(own) < (main_road ? 0.15f : 0.4f)) return unit(hash32(own));
    if (main_road && (dx != 0 || dy != 0)) {
        const int way = (int)std::lround(std::atan2(dy, dx) / 0.785398163397448) & 3;  // east, north-east, north, north-west
        const double c = std::cos(way * 0.785398163397448), sn = std::sin(way * 0.785398163397448), line = (c * y - sn * x) / 300.0, along = (c * x + sn * y) / 15000.0;
        return unit(hash2((int32_t)std::floor(line) * 4 + way, (int32_t)std::floor(along), salt + 0x51u));
    }
    return unit(hash2((int32_t)std::floor(x / 2000.0), (int32_t)std::floor(y / 2000.0), salt));
}

void place_lamps(const scen::TileNetworks& tn, const std::function<bool(double, double)>& keep, std::vector<RoadLamp>& out, PlaceStats& st,
                 const std::function<LampHead(const scen::LampRule&)>& head_of, const PlaceOptions& opt, const BuiltMap* built_in) {
    std::vector<double> px, py, cum;
    BuiltMap own;
    if (!built_in) { add_density(tn, own); built_in = &own; }
    const BuiltMap& bm = *built_in;
    std::unordered_set<uint64_t> mast_cells;  // junction high masts: at most one group per 800 m cell
    // Junctions of lit main roads (three or more arterial chain ends at one node): real towns add corner
    // luminaires there (FHWA lighting handbook ch. 7). Counted first, lit once each.
    auto node_key = [](const scen::LL& q) { return ((uint64_t)(uint32_t)std::lround(q.lat * 1e5) << 32) | (uint32_t)std::lround(q.lon * 1e5); };
    auto main_road = [&](const scen::Chain& c) -> bool {
        if (c.count < 2 || c.def >= tn.defs.size() || !tn.defs[c.def]) return false;
        const scen::RoadType* rt = tn.defs[c.def]->resolve(c.subtype);
        return rt && rt->cls >= scen::ROAD_MAIN;
    };
    std::unordered_map<uint64_t, uint8_t> main_ends;
    for (const scen::Chain& c : tn.dsf.chains)
        if (main_road(c))
            for (uint32_t e : {c.first, c.first + c.count - 1}) { uint8_t& k = main_ends[node_key(tn.dsf.pts[e])]; if (k < 255) ++k; }
    std::unordered_set<uint64_t> junctions_lit;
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
    const Streets streets = find_streets(tn);
    const size_t first_lamp = out.size();
    std::vector<LampSpot> spots;  // where each lamp added here is along its street
    std::unordered_map<const scen::LampRule*, const Cdf*> cdfs;
    for (size_t ci = 0; ci < tn.dsf.chains.size(); ++ci) {
        const scen::Chain& c = tn.dsf.chains[ci];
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
        // Adds a lamp at `s` metres along this road piece, with its street's data.
        auto add = [&](RoadLamp& L, double s, double dx, double dy) {
            double a = std::atan2(dx, dy);
            if (a < 0) a += 3.14159265358979;
            L.road = (uint8_t)rt->cls;
            L.dir = (uint8_t)((int)std::lround(a / 3.14159265358979 * 256.0) & 255);
            L.gap = streets.part[ci].gap;
            L.block = streets.part[ci].block;
            out.push_back(L);
            spots.push_back({streets.part[ci].street, streets.along(ci, s, len)});
            ++st.lamps;
        };
        const uint32_t chain_seed = hash2((int32_t)std::lround(px[0] * 8), (int32_t)std::lround(py[0] * 8), c.subtype);
        // Lamps between towns: kept or dropped by the options (auto: by region). Inside built-up areas always kept.
        const bool dark = rural_roads_dark(lat0 + py[0] / kDegLat, lon0 + px[0] / kx);
        const bool motorway_ok = opt.motorway > 0 || (opt.motorway < 0 && !dark);
        const bool country_ok = opt.country > 0 || (opt.country < 0 && !dark);
        const bool hwy_road = rt->cls == scen::ROAD_MOTORWAY, main_rd = rt->cls == scen::ROAD_MAIN;
        const bool rural_ok = hwy_road ? motorway_ok : country_ok;
        const bool heritage = heritage_centre(lat0 + py[0] / kDegLat, lon0 + px[0] / kx) || heritage_centre(lat0 + py.back() / kDegLat, lon0 + px.back() / kx);

        for (size_t ri = 0; ri < rt->lamps.size(); ++ri) {
            const scen::LampRule& r = rt->lamps[ri];
            const LampHead head = head_of ? head_of(r) : LampHead{};
            const Cdf*& cdf = cdfs[&r];
            if (!cdf) cdf = &cdf_for(r.prd, r.amp);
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
                float n = freq_noise(x, y, r.prd, r.amp, *cdf);
                if (n >= r.freq_lo && n < r.freq_hi) {
                    double lat = lat0 + (y + hy) / kDegLat, lon = lon0 + (x + hx) / kx;
                    if (keep(lat, lon) && (rural_ok || near_built(lat, lon))) {
                        RoadLamp L{};
                        L.lat = lat;
                        L.lon = lon;
                        // Main roads carry main-road lamps (about 2.2x a side street's output, docs/05), also where the
                        // road file puts a side-street lamp model on them, as X-Plane's own does.
                        const uint8_t kind = main_rd ? std::max<uint8_t>(r.kind, scen::LAMP_PRIMARY) : (uint8_t)r.kind;
                        L.kind = kind;
                        L.head_m = head.ok ? head.y : r.kind == scen::LAMP_HIGHWAY ? 12.5f : r.kind == scen::LAMP_PRIMARY ? 10.0f : 8.5f;
                        // Lamp technology in the region's proportions (lamp_tech); per-lamp brightness spread; a few lamps are out.
                        const float u = lamp_tech(x, y, dx, dy, 0xD157u + (uint32_t)lat0 * 131u + (uint32_t)lon0, kind != scen::LAMP_RESIDENTIAL, h);
                        const RegionMix mix = region_mix(lat, lon);
                        // Highways keep sodium longest, arterials sit between highways and side streets (cities
                        // convert residential streets first): the orange arterial grid over white neighbourhoods.
                        if (kind == scen::LAMP_HIGHWAY) L.color = u < mix.hwy_hps ? 0 : 2;
                        else {
                            float hps = kind == scen::LAMP_PRIMARY ? 0.4f * mix.res_hps + 0.6f * mix.hwy_hps : mix.res_hps;
                            float v = (u - hps) / std::max(1e-3f, 1.0f - hps) * (1.0f - mix.res_hps);  // LED split as in the region
                            L.color = u < hps ? 0 : v < mix.res_2700 ? kColor2700 : (v -= mix.res_2700) < mix.res_3000 ? 1 : v < mix.res_3000 + mix.res_cool ? 3 : 2;
                            // Historic centres: about a third of the side-street lamps are lanterns (low, warm, dimmer).
                            if (kind == scen::LAMP_RESIDENTIAL && heritage && heritage_centre(lat, lon) && unit(hash32(h ^ 0x1A27u)) < 0.35f) {
                                L.kind = kKindLantern;
                                L.color = kColor2700;
                                L.head_m = 4.5f;
                            }
                        }
                        if (unit(hash32(h ^ 0x5DEECE66u)) < kDeadShare) { h = hash32(h + 1); s += r.dist_min + (r.dist_max - r.dist_min) * unit(h); continue; }
                        L.level = (uint8_t)(hash32(h ^ (uint32_t)std::lround(s * 4)) & 3);
                        if (head.nlights) L.level |= (uint8_t)(head.lights[hash32(h ^ 0x11A7u) % head.nlights] << 2);  // X-Plane picks a variant per lamp
                        add(L, s, dx, dy);
                    }
                }
                h = hash32(h + 1);
                s += r.dist_min + (r.dist_max - r.dist_min) * unit(h);
            }
        }

        // --- far traffic and roadside commercial light on lit arterials and highways. From the air these are
        // much of a city's light: freeways read as white/red streams, arterials are dotted with car parks and
        // petrol stations. Far only: up close X-Plane draws its own cars and buildings.
        const int top = hwy_road ? scen::LAMP_HIGHWAY : main_rd ? scen::LAMP_PRIMARY : scen::LAMP_RESIDENTIAL;
        const bool hwy = hwy_road;
        size_t seg = 0;
        double at_s = 0, at_dx = px[1] - px[0], at_dy = py[1] - py[0];
        // Point on the chain at arc length s, pushed `side` metres to the right of travel.
        auto at = [&](double s, double side, double& x, double& y) {
            while (seg + 2 < c.count && cum[seg + 1] < s) ++seg;
            while (seg > 0 && cum[seg] > s) --seg;
            double sl = cum[seg + 1] - cum[seg], t = sl > 1e-6 ? (s - cum[seg]) / sl : 0.0;
            double dx = px[seg + 1] - px[seg], dy = py[seg + 1] - py[seg], dl = std::hypot(dx, dy);
            x = px[seg] + dx * t; y = py[seg] + dy * t;
            if (dl > 1e-6) { x += dy / dl * side; y -= dx / dl * side; }
            at_s = s; at_dx = dx; at_dy = dy;
        };
        auto emit = [&](double x, double y, uint8_t kind, uint8_t color, float head, uint32_t hh, uint8_t far_only = 1) {
            double lat = lat0 + y / kDegLat, lon = lon0 + x / kx;
            if (!keep(lat, lon)) return;
            RoadLamp L{};
            L.lat = lat; L.lon = lon; L.kind = kind; L.color = color; L.head_m = head;
            L.level = (uint8_t)(hh & 3); L.far_only = far_only;
            add(L, at_s, at_dx, at_dy);
        };
        auto is_built = [&](double x, double y) { return built(lat0 + y / kDegLat, lon0 + x / kx); };
        const RegionMix rmix = region_mix(lat0 + py[0] / kDegLat, lon0 + px[0] / kx);
        const double halfw = std::max(3.0, (double)rt->width * 0.5);
        // Corner lamps at junctions of lit main roads: two, on opposite corners, at the arterials' lamp height.
        if (main_rd) {
            for (int end = 0; end < 2; ++end) {
                const uint32_t pi = end ? c.count - 1 : 0, qi = end ? c.count - 2 : 1;
                const uint64_t key = node_key(p[pi]);
                auto it = main_ends.find(key);
                if (it == main_ends.end() || it->second < 3 || !junctions_lit.insert(key).second) continue;
                if (!rural_ok && !near_built(lat0 + py[pi] / kDegLat, lon0 + px[pi] / kx)) continue;
                double dx = px[pi] - px[qi], dy = py[pi] - py[qi];
                const double dl = std::hypot(dx, dy);
                if (dl < 1e-6) continue;
                dx /= dl; dy /= dl;
                at_s = end ? len : 0; at_dx = dx; at_dy = dy;
                const double r = halfw * 1.4 + 4.0;
                uint32_t jh = hash32((uint32_t)(key ^ (key >> 32)) ^ 0x1C7u);
                const float hps = 0.4f * rmix.res_hps + 0.6f * rmix.hwy_hps, u = unit(jh);
                const uint8_t col = u < hps ? 0 : residential_color(rmix, (u - hps) / std::max(1e-3f, 1.0f - hps) * (1.0f - rmix.res_hps) + rmix.res_hps);
                for (double a : {0.785398, 3.926991}) {  // 45 and 225 degrees from the road: opposite corners
                    const double ca = std::cos(a), sa = std::sin(a);
                    emit(px[pi] + (dx * ca - dy * sa) * r, py[pi] + (dx * sa + dy * ca) * r, scen::LAMP_PRIMARY, col, 10.0f, jh = hash32(jh + 1), 0);
                }
                // Petrol stations and shopping corners: the white knots where two boulevards cross.
                jh = hash32(jh ^ 0x5C09u);
                if (opt.extras > 0.01f && unit(jh) < 0.5f * opt.extras * rmix.lots && near_built(lat0 + py[pi] / kDegLat, lon0 + px[pi] / kx))
                    for (int k = 5 + (int)(jh % 6); k > 0; --k) {
                        const uint32_t kh = hash32(jh + 0x300u + (uint32_t)k), kc = hash32(kh);
                        const double a = 6.28318530718 * unit(kh), out_m = halfw + 12.0 + 55.0 * unit(kc);
                        emit(px[pi] + std::cos(a) * out_m, py[pi] + std::sin(a) * out_m, kKindLot, unit(hash32(kc)) < 0.35f ? 3 : 2, 8.0f, kh);
                    }
            }
        }
        // Main roads inside built-up areas whose road type has no lamps (simHeaven leaves most of its main roads
        // dark): real towns light them first. Lamps on alternating sides about 45 m apart (US standards: up to 46 m
        // on collectors, docs/05), in the arterials' lamp mix.
        if (!lit && main_rd) {
            uint32_t mh = hash32(chain_seed ^ 0xA27E1u);
            double side = unit(mh) < 0.5f ? -1.0 : 1.0;
            for (double s = unit(mh) * 45.0; s < len; mh = hash32(mh + 1), s += 41.0 + 8.0 * unit(mh), side = -side) {
                double x, y;
                at(s, side * (halfw + 1.0), x, y);
                if (!near_built(lat0 + y / kDegLat, lon0 + x / kx) || unit(hash32(mh ^ 0xDEADu)) < kDeadShare) continue;
                const float hps = 0.4f * rmix.res_hps + 0.6f * rmix.hwy_hps, u = lamp_tech(x, y, at_dx, at_dy, 0xD157u + (uint32_t)lat0 * 131u + (uint32_t)lon0, true, mh);
                const uint8_t col = u < hps ? 0 : residential_color(rmix, (u - hps) / std::max(1e-3f, 1.0f - hps) * (1.0f - rmix.res_hps) + rmix.res_hps);
                emit(x, y, scen::LAMP_PRIMARY, col, 10.0f, mh, 0);
            }
        }
        // Unlit side roads inside built-up areas: X-Plane's road type has no lamps, but real towns light these
        // streets. Sparse, low side-street lamps, drawn like our other lamps (from X-Plane's lamp range out).
        // Japan: security lights (防犯灯) on utility poles, ~30 m apart and dim (Panasonic, Yokohama spec): closer
        // and dimmer here, so the same light per street comes as finer cool-white dots.
        if (!lit && !main_rd && !hwy) {
            const bool jp = std::strcmp(rmix.name, "Japan") == 0;
            const double gap = jp ? 55.0 : 100.0, var = jp ? 35.0 : 80.0;
            uint32_t uh = hash32(chain_seed ^ 0x0711u);
            for (double s = 10.0 + unit(uh) * gap; s < len; uh = hash32(uh + 1), s += gap + var * unit(uh)) {
                double x, y;
                uh = hash32(uh + 1);
                at(s, (unit(uh) < 0.5f ? -1.0 : 1.0) * (halfw + 1.0), x, y);
                if (!is_built(x, y) || unit(hash32(uh ^ 0xDEADu)) < kDeadShare) continue;
                const float d = lamp_tech(x, y, 0, 0, 0xD157u + (uint32_t)lat0 * 131u + (uint32_t)lon0, false, uh);
                if (jp) { emit(x, y, kKindSecurity, unit(hash32(uh ^ 0x7Au)) < 0.8f ? 3 : 2, 6.0f, uh, 0); continue; }
                const bool lantern = heritage && heritage_centre(lat0 + y / kDegLat, lon0 + x / kx) && unit(hash32(uh ^ 0x1A27u)) < 0.35f;
                emit(x, y, lantern ? kKindLantern : scen::LAMP_RESIDENTIAL, lantern ? kColor2700 : residential_color(rmix, d), lantern ? 4.5f : 7.0f, uh, 0);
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
                    emit(px[0] + (unit(kh) - 0.5) * 60.0, py[0] + (unit(hash32(kh)) - 0.5) * 60.0, kKindMast, color, 40.0f, kh);  // masts: 38-53 m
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
        // Shop fronts, signs and small car parks: what makes a boulevard a line and not a row of lamps. More where the strip is busy.
        if (!hwy && opt.extras > 0.01f) {
            uint32_t sh = hash32(chain_seed ^ 0x5409Fu);
            seg = 0;
            for (double s = 40.0 * unit(sh); s < len; s += 14.0 + 32.0 * unit(sh)) {
                double x, y;
                sh = hash32(sh + 1);
                at(s, (unit(sh) < 0.5f ? -1.0 : 1.0) * (halfw + 6.0 + 24.0 * unit(hash32(sh ^ 0x33u))), x, y);
                sh = hash32(sh + 1);
                if (unit(sh) > opt.extras * rmix.lots * (0.25f + 0.75f * value_noise(x / 900.0, y / 900.0, 0x5409u)) || !is_built(x, y)) continue;
                const float w = unit(hash32(sh ^ 0xC03u));
                emit(x, y, kKindLot, w < 0.12f ? 0 : w < 0.35f ? 1 : w < 0.8f ? 2 : 3, 5.0f, sh);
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
            if (unit(ch) > 0.25f * opt.extras * mix.lots * (0.4f + value_noise(x / 1500.0, y / 1500.0, 0x10A7u))) continue;
            const uint8_t color = unit(hash32(ch ^ 0xC01u)) < mix.res_hps ? 0 : unit(hash32(ch ^ 0xC02u)) < 0.4f ? 3 : 2;
            const int n = 3 + (int)(hash32(ch ^ 0x77u) % 5);
            for (int k = 0; k < n; ++k) {
                uint32_t kh = hash32(ch + 0x100u + (uint32_t)k);
                emit(x + (unit(kh) - 0.5) * 45.0, y + (unit(hash32(kh)) - 0.5) * 45.0, kKindLot, color, 9.0f, kh);
            }
        }
    }
    number_lamps(out, first_lamp, spots, streets.length.size());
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
