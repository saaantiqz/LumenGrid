// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/far_look.h"
#include "spike/stream_logic.h"

#include "common/geo.h"
#include "lamps/streets.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace lg::spike {

// ---- a placed lamp as a light --------------------------------------------------------------------
// Candela by kind: residential, primary, highway, headlights, taillights, car park, house, junction mast,
// heritage lantern, Japanese security light. Where each number comes from: docs/05 and docs/07.
static const float kKindCd[lamps::kNumKinds] = {7500.0f, 19500.0f, 28300.0f, 4500.0f, 1800.0f, 14000.0f, 3500.0f, 26000.0f, 4500.0f, 3400.0f};

// No two neighbourhoods are lit alike: side streets are up to 1.7 times as strong or as weak, changing over about 800 m. In steps, so
// that a piece keeps few kinds of light (PackedKind).
static float neighbourhood(double lat, double lon) {
    const double u = lat * 139.0, w = lon * 139.0 * std::cos(lat * geo::kDeg), fu = std::floor(u), fw = std::floor(w);
    auto at = [](double a, double b) {
        uint32_t h = (uint32_t)(int32_t)a * 0x9E3779B1u ^ (uint32_t)(int32_t)b * 0x85EBCA77u;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
        return (h & 1023) / 511.5f - 1;
    };
    auto ease = [](double t) { return (float)(t * t * (3 - 2 * t)); };
    const float a = ease(u - fu), b = ease(w - fw);
    const float n = (at(fu, fw) * (1 - a) + at(fu + 1, fw) * a) * (1 - b) + (at(fu, fw + 1) * (1 - a) + at(fu + 1, fw + 1) * a) * b;
    return std::exp2(0.2f * std::round(4 * n));
}

LodLight lamp_light(const lamps::RoadLamp& l, float x, float y, float z, const XpLight* table) {
    LodLight o{};
    o.x = x; o.y = y; o.z = z;
    const float* own = lamp_color(l.color);
    float c[3] = {own[0], own[1], own[2]};
    o.cd = kKindCd[l.kind % lamps::kNumKinds] * kLevel[l.level & 3];
    const int xi = lamps::lamp_xp_light(l.level);
    if (table && xi > 0 && xi < lamps::kNumXpLights && table[xi].cd > 0 && (l.kind <= scen::LAMP_HIGHWAY || l.kind == lamps::kKindLantern)) {
        for (int k = 0; k < 3; ++k) c[k] = table[xi].rgb[k];
        const float xcd = table[xi].cd / kXpDefaultBright;
        o.cd = l.road >= scen::ROAD_MAIN ? std::max(o.cd, xcd) : xcd;  // main roads and motorways: never dimmer than real ones
    }
    if (l.kind <= scen::LAMP_HIGHWAY && l.road < 2) o.cd *= neighbourhood(l.lat, l.lon);
    const float m = std::max({c[0], c[1], c[2], 1e-3f});
    o.r = c[0] / m; o.g = c[1] / m; o.b = c[2] / m;
    o.far_only = l.far_only;
    o.cls = l.kind == lamps::kKindHeadlights || l.kind == lamps::kKindTaillights ? kClsTraffic
            : l.kind == lamps::kKindHouse                                       ? kClsHouse
            : l.kind == scen::LAMP_HIGHWAY                                      ? kClsMotorway
                                                                                : kClsStreet;
    o.road = l.road; o.dir = l.dir; o.step = l.step; o.gap = l.gap; o.block = l.block;
    o.pal = l.color;
    // The same random byte in every piece the lamp is part of: which lamps switch on first or go off at night must
    // not change when a big piece hands over to small ones.
    uint32_t h = (uint32_t)(int32_t)std::lround(l.lat * 1e6) * 0x9E3779B1u ^ (uint32_t)(int32_t)std::lround(l.lon * 1e6) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13;
    o.rnd = (uint8_t)(h >> 24);
    return o;
}

// ---- which lamps are drawn -----------------------------------------------------------------------
// Rows kept by road class (path, side street, main road, motorway): the more important, the longer.
static const float kRowsByRoad[4] = {1.3f, 1.0f, 0.65f, 0.3f};
// What takes each class from its strength close by (side 9,700, main 15,600, motorway 22,600 cd at the default
// brightness) to 1 : 2.2 : 5.
static const float kRealByRoad[4] = {1.0f, 1.0f, 1.37f, 2.14f};
// And on top of that what X-Plane's picture takes from the difference again: 12 times the strength looks only about twice as bright
// (measured on 1,400 single lamps in a user's picture from 35,000 ft, 2026-12-26), so all streets looked the same.
static const float kShownByRoad[4] = {0.6f, 0.6f, 8.0f, 3.0f};
// No lamp looks stronger than this many cd do from 1 km. X-Plane draws every lamp as a solid square of about 3 x 3 pixels, however weak
// it is: up to 2.0 most of them were at full white out to 4 km, fat white blobs, all the same (user's picture out of an A320, 2026-12-23).
static const float kMostByRoad[4] = {140, 140, 2000, 1200};
// How different the lamps of a road are from each other: up to 2 to the power of this, stronger and weaker.
static const float kUnlike[4] = {2.6f, 2.6f, 1.3f, 1.0f};
constexpr float kHidden = 0.55f;              // of the side-street lamps: behind trees and houses, not drawn
constexpr float kShops = 3.0f, kShopMost = 2000;  // shop fronts, signs and car parks, like kShownByRoad and kMostByRoad
static const float* far_color(int pal) {
    static const auto table = [] {
        std::array<std::array<float, 3>, 8> t{};
        for (int p = 0; p < 8; ++p)
            for (int i = 0; i < 3; ++i) t[p][i] = std::pow(lamp_color(p)[i], p == 1 ? 1.2f : p == 2 ? 0.95f : p == 7 ? 1.1f : 1.0f);  // (as in the photos, through X-Plane's picture)
        return t;
    }();
    return table[pal & 7].data();
}
static void region_color(LodLight& l, float k) {
    if (l.pal == 255) return;
    const float* own = far_color(l.pal);
    l.r += (own[0] - l.r) * k; l.g += (own[1] - l.g) * k; l.b += (own[2] - l.b) * k;
}
constexpr float kLampGapM = 30.0f;   // typical distance between lamps along a lit street, both sides together
constexpr float kMinGraze = 0.018f;  // near the horizon the ground is seen at almost no angle
constexpr double kEarthR = 6371000.0;
// Lamps `alpha` apart on screen, a little closer together far out, where haze takes most of their light: the last
// 100 km stay a soft glow instead of a few single dots. From high up the view is steeper and shows far more streets
// apart from each other: wider gaps there keep the number of lights about the same at every altitude, three times as wide at
// 35,000 ft. Past 40 km only twice (until 2.0 the same: the towns out there were rows of single dots).
static inline float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
static inline float across_m(double d, float alpha, double height) {
    const double q = d / 60000.0, wider = 5500.0 + 5500.0 * smooth(20000.0f, 60000.0f, (float)d);  // (always more with the distance: LeftOut counts on it)
    return (float)(alpha * (1.0 + std::clamp(height, 0.0, 14000.0) / wider) * d / std::sqrt(1.0 + q * q));
}
// What a street needs, seen from one point. c: cosine between the street and the line of sight.
struct Need {
    float s, r;  // log2 of the lamp spacing that is enough (in kLampStepM), and of the street spacing (in metres)
    float on;    // 0 close by (every lamp is drawn) .. 1
};
static inline Need street_need(float across, float graze, float c, float rows) {
    // How a metre along the street, and a metre between it and the next one, look from the camera (1 = seen square
    // on). Any street that does not run straight away from us looks nearly level, close to the ones behind it.
    const float c2 = std::min(1.0f, c * c), along = std::sqrt(1.0f - c2 + c2 * graze * graze + 0.0025f), between = std::min(1.0f, graze / along);
    return {std::log2(across / along / lamps::kLampStepM), std::log2(rows * across / between), smooth(6.0f, 15.0f, across)};
}
struct Seen { float across, graze, down, sx, sz; double d; };  // down: sine of the angle one looks down at; sx, sz: direction to the camera on the ground
static inline Seen see(double dx, double dy, double dz, float alpha) {
    const double r2 = dx * dx + dz * dz, r = std::sqrt(r2) + 1e-6, d = std::sqrt(r2 + dy * dy) + 1e-6;
    const float down = (float)(dy / d);
    return {across_m(d, alpha, dy + r2 / (2.0 * kEarthR)), std::max(kMinGraze, down), std::max(0.0f, down), (float)(dx / r), (float)(dz / r), d};
}
// X-Plane draws every lamp up to about 21 km (from 2,300 m); just past that more streets stay than further out, so the
// city does not get emptier in one step there.
static inline float rows_at(double d, float rows) { return rows * (1.0f - 0.4f * smooth(14000.0f, 21000.0f, (float)d) * (1.0f - smooth(24000.0f, 48000.0f, (float)d))); }
// X-Plane's haze takes exp(-(d / 100 km)^2) of what a light looks like (docs/07): far less gets through from 100 km than on a clear
// night, and the towns near the horizon went dark. Part of it is given back, at most kLiftMost x the intensity, and
// only seen from high up: from low down the far towns lie in one line, which became a white band (user's pictures, 2026-12-23 and 28).
// (Up to 8 x until 2026-12-28. From 35 km up there is no haze to speak of, and everything past 95 km was burnt out: user's picture.)
constexpr double kLiftMost = 2.5;
static inline float haze_lift(const Seen& s) {
    const double q = s.d / 100000.0;
    if (q < 0.2) return 1.0f;  // X-Plane's own lamps are there to compare with
    return 1.0f + ((float)std::min(kLiftMost, std::exp(1.4 * (q * q - 0.04))) - 1.0f) * smooth(0.03f, 0.08f, s.down);
}
// See wide_view. Close by the lamps lie apart and stay as they are; towards the horizon, where a town is a few pixels high, they get
// weaker once more, and nothing of what the haze takes is given back. (Outside, a file is for all heights of the camera, so it cannot go
// by how flat the town is seen.) In a view of 110 degrees over Los Angeles that took the burnt out pixels past 40 km from 20 % to 2 %.
struct FarEase {
    explicit FarEase(float w) : far(1 - w), farther(1 - std::pow(w, 0.65f)), lift(w * w) {}
    float operator()(const Seen& s) const {
        const float d = (float)s.d;
        return (1 - far * smooth(15000.0f, 50000.0f, d)) * (1 - farther * smooth(25000.0f, 80000.0f, d)) * (1 + (haze_lift(s) - 1) * lift);
    }
    float far, farther, lift;
};
float wide_view(float pixel) { return std::clamp(std::pow(0.000785f / std::max(pixel, 1e-6f), 1.9f), 0.25f, 1.0f); }
// The angle from which on all of the light is fine, in a view 74 degrees wide 1.5 degrees; the wider the view, the more lamps on a pixel.
// Close by the lamps lie apart; past 25 km the haze takes more and more of them.
float flat_share(double d, float down, float wide) {
    const float m = (float)d, enough = std::min(0.027f / wide, kFlatMost) * smooth(2500.0f, 11000.0f, m) * (1.0f - 0.8f * smooth(25000.0f, 110000.0f, m));
    if (down >= enough) return 1.0f;
    const float x = std::max(0.0f, down / enough);
    return std::max(kFlatLeast, x * std::sqrt(std::sqrt(x)));  // (one that starts higher up and falls evenly also dims a city seen from 800 m, which needs none of it)
}
static inline float street_cos(const Seen& s, float th) { return s.sx * std::sin(th) - s.sz * std::cos(th); }

// Both measured on three pictures from 8 to 11 km up: with a view 72, 73 and 83 degrees wide the ground light is half gone
// at 14.0, 13.5 and 12.35 km. That goes with the square root of the zoom, as if X-Plane weighed how large and how bright
// a patch of light looks.
double ground_light_mid(double hfov_deg) {
    const double half = std::clamp(hfov_deg, 10.0, 150.0) * (3.14159265358979 / 360.0);
    return std::clamp(13600.0 * std::sqrt(std::tan(0.6327) / std::tan(half)), 5000.0, 50000.0);  // 0.6327: half of 72.5 degrees
}
constexpr float kGroundFull = 0.87f, kGroundGone = 1.13f;  // of that distance: all there / none left
float glow_share(double d, double ground_mid) { return smooth(kGroundFull, kGroundGone, (float)(d / ground_mid)); }

// Seen flat, a side street loses light even where the ground is lit, because houses and trees hide the ground.
float glow_near(double d, float down) {
    const float dm = (float)d;
    return 1.0f + 0.5f * smooth(4600.0f, 8500.0f, dm) * std::max(0.0f, 1.0f - 1.5f * down) * (1.0f - 0.6f * smooth(20000.0f, 60000.0f, dm));
}
// The lit ground adds up to 2.5 x the lamp itself seen straight from above, less the flatter one looks. That much only around the
// place where the ground light ends, so that no edge shows there; further out, and from so high up that there is none, a tenth of it.
// Until 2.0 all of it everywhere: from 35,000 ft every side street was as bright as an avenue, and all of them white (user's
// pictures over Paris, 2026-12-26).
float glow_far(double d, float down, double ground_mid) {
    const float past = std::max(smooth(1.15f, 1.9f, (float)(d / ground_mid)), smooth(0.88f, 1.08f, (float)(d * down / ground_mid)));
    return glow_near(d, down) + (2.7f - 2.5f * past) * down * smooth(0.08f, 0.4f, down);
}
// A piece that holds both strengths covers all the places: its lamps are mixed from the two (LightFx::glow_dataref), so
// whatever lies between them can be shown without a new file.
struct Glow { float near_t, far_t; };
static Glow glow_at(const FarView& v, const Seen& s, const Seen* also) {
    Glow g{glow_near(s.d, s.down), glow_far(s.d, s.down, v.ground_mid)};
    if (v.states == (kGlowNear | kGlowFar))
        for (int i = 0; i < v.n_also; ++i) {
            g.near_t = std::min(g.near_t, glow_near(also[i].d, also[i].down));
            g.far_t = std::max(g.far_t, glow_far(also[i].d, also[i].down, v.ground_mid));
        }
    return g;
}
void glow_range(const FarView& v, float x, float z, float* near_t, float* far_t) {
    Seen also[FarView::kMaxAlso];
    for (int i = 0; i < v.n_also; ++i) also[i] = see(v.also[i].x - x, v.also[i].y, v.also[i].z - z, v.alpha);
    const Glow g = glow_at(v, see(v.x - x, v.y, v.z - z, v.alpha), also);
    *near_t = g.near_t; *far_t = g.far_t;
}
// By road class: main roads and motorways hardly change where the ground light ends.
static const float kGlowByRoad[4] = {1.0f, 1.0f, 0.25f, 0.15f};
// Intensity for a lamp that has to look `times` as bright. Measured on lamps made 7 x stronger; weak ones follow a power
// of 0.55 (docs/07), these came out 1.7 x brighter than that.
static inline float cd_for(float times) { return std::pow(times, 1.45f); }

// Held long before it is needed (the camera covers 2 to 3 km until a lamp is missed), and asked for again a little later.
uint8_t glow_states(double nearest, double farthest, double ground_mid) {
    return (uint8_t)((nearest < 1.9 * ground_mid ? kGlowNear : 0) | (farthest > 0.45 * ground_mid ? kGlowFar : 0));
}
bool glow_outdated(uint8_t states, double nearest, double farthest, double ground_mid) {
    return states && ((!(states & kGlowNear) && nearest < 1.4 * ground_mid) || (!(states & kGlowFar) && farthest > 0.65 * ground_mid));
}

// Most lamps of a piece are left out from far away. This finds most of those with one look into a table: for each street
// direction, step and road class the narrowest street spacing that can still be wanted from any of the places. Every
// bound is taken on the safe side over the whole piece, so nothing that would be drawn is ever refused here.
constexpr int kOutDirs = 16;
constexpr float kWanted = 0.1f;  // a lamp wanted less than this is left out
class LeftOut {
public:
    LeftOut(const std::vector<LodLight>& in, const FarView& v, const float (&lrow)[4]) {
        for (auto& a : min_gap_) for (auto& b : a) for (float& g : b) g = 1e9f;
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (const LodLight& l : in) {
            const float p[3] = {l.x, l.y, l.z};
            for (int i = 0; i < 3; ++i) { lo[i] = std::min(lo[i], p[i]); hi[i] = std::max(hi[i], p[i]); }
        }
        if (!v.round) add(v.x, v.y, v.z, lo, hi, v, lrow);
        for (int i = 0; i < v.n_also; ++i) add(v.also[i].x, v.also[i].y, v.also[i].z, lo, hi, v, lrow);
    }
    bool operator()(const LodLight& l, float lgap) const {
        return (l.gap == 255 ? 1e8f : lgap) < min_gap_[l.dir * kOutDirs / 256][std::min<int>(l.step, 15)][l.road & 3];
    }
private:
    void add(double x, double y, double z, const float* lo, const float* hi, const FarView& v, const float (&lrow)[4]) {
        constexpr double kPi = 3.14159265358979;
        const double cx = 0.5 * (lo[0] + hi[0]), cz = 0.5 * (lo[2] + hi[2]), half = std::hypot(hi[0] - cx, hi[2] - cz) + 1.0;
        const double mid = std::hypot(x - cx, z - cz), r0 = std::max(0.0, mid - half), r1 = mid + half;
        const double y0 = y - hi[1], y1 = y - lo[1], yn = y0 > 0 ? y0 : y1 < 0 ? -y1 : 0.0;  // yn: the least height difference
        const double d0 = std::hypot(r0, yn), d1 = std::hypot(r1, std::max(std::fabs(y0), std::fabs(y1)));
        const float across = across_m(d0, v.alpha, y0 + r0 * r0 / (2.0 * kEarthR)), on = smooth(6.0f, 15.0f, across);
        const float graze = std::max(kMinGraze, (float)std::clamp(y1 / std::max(1.0, d0), 0.0, 1.0));
        const float rows = v.rows * (1.0f - 0.4f * smooth(14000.0f, 21000.0f, (float)d1) * (1.0f - smooth(24000.0f, 48000.0f, (float)d0)));
        if (on < 0.01f) { for (auto& a : min_gap_) for (auto& b : a) for (float& g : b) g = -1e9f; return; }
        // Angle between a street of each group and the line of sight, from anywhere in the piece.
        const double to = std::atan2(x - cx, -(z - cz)), wide = (r0 > 0 ? std::asin(std::min(1.0, half / mid)) : kPi) + kPi / (2 * kOutDirs) + 0.01;
        for (int di = 0; di < kOutDirs; ++di) {
            const double a = std::remainder(to - (di + 0.5) * kPi / kOutDirs, kPi);  // 0: along the line of sight (street_cos is cos(to - th))
            const double least = std::max(0.0, std::fabs(a) - wide), most = std::min(kPi / 2, std::fabs(a) + wide);
            const float cmax = (float)std::cos(least), cmin = (float)std::cos(most);
            const float s = street_need(across, graze, cmin, rows).s;  // lamps closest together: seen square on
            const float between_r = street_need(across, graze, cmax, rows).r;  // streets closest together: seen end on
            for (int st = 0; st < 16; ++st) {
                const float w1 = 1 - on * (1 - std::clamp(st - s + 0.01f, 0.0f, 1.0f));
                if (w1 < kWanted) continue;
                const float need = 1 - (1 - kWanted / w1) / on;  // what the clamp in far_lights must reach
                for (int road = 0; road < 4; ++road) {
                    float& g = min_gap_[di][st][road];
                    g = std::min(g, need <= 0 ? -1e9f : between_r + lrow[road] + 0.5f * (need - 1) - 0.02f);
                }
            }
        }
    }
    float min_gap_[kOutDirs][16][4];
};

// A street lamp as a window seat shows it (photos over Los Angeles, 2021 to 2026): side streets are faint specks, half of them hidden by
// trees and houses, each of its own strength; boulevards and motorways are lines. X-Plane draws every lamp as a solid square of 3 x 3
// pixels, however weak: at full strength those are white blobs, all the same. So no lamp looks stronger than kMostByRoad (cd at 1 km).
// gone: the part of the side-street lamps that is left out; unlike: how different they are (1: as in the photos). False: not drawn.
constexpr double kNearLook = 4000.0;  // closer than this the files do not depend on the camera: they are made for this distance
static bool own_light(LodLight& q, double d, float gone, float unlike, float* share) {
    const int road = q.road & 3;
    const float was = q.cd, u = ((q.rnd * 167 + 13) & 255) / 255.0f, km2 = (float)(d * d * 1e-6);
    const bool shop = q.far_only && road >= 2;
    float cd = shop ? std::min(was * kShops, kShopMost * km2) : std::min(was * kShownByRoad[road], kMostByRoad[road] * km2);
    if (road >= 2) { q.cd = cd * std::exp2(unlike * kUnlike[road] * (2 * u - 1)); return true; }
    const float here = std::clamp((u - gone) / 0.06f + 1.0f, 0.0f, 1.0f);
    if (here < 0.03f) return false;
    if (share) *share = std::max(0.1f, (1 - gone) * 1.2f * std::pow(cd / was, 0.65f));
    q.cd = cd * here * std::exp2(unlike * kUnlike[road] * (2 * (u - gone) / (1 - gone) - 1));
    return true;
}
bool near_light(LodLight& l, bool closest) {
    if (l.cls != kClsStreet && l.cls != kClsMotorway) return true;
    // The closest ones stand next to X-Plane's own lamps: more of them, stronger, and not so different from each other.
    if (!own_light(l, kNearLook, closest ? 0.5f * kHidden : kHidden, closest ? 0.6f : 1.0f, nullptr)) return false;
    if (closest) l.cd *= 1.4f;
    region_color(l, closest ? 0.5f : 0.8f);  // (whiter, as X-Plane has them, they were a grey patch in a golden city after a fast climb)
    return true;
}

void far_lights(const std::vector<LodLight>& in, const FarView& v, std::vector<LodLight>& out) {
    out.clear();
    if (in.empty()) return;
    float lgap[256], lrow[4];
    for (int i = 0; i < 256; ++i) lgap[i] = std::log2(lamps::gap_m((uint8_t)i));
    for (int i = 0; i < 4; ++i) lrow[i] = std::log2(kRowsByRoad[i]);
    const LeftOut left_out(in, v, lrow);
    const FarEase ease(v.wide);
    for (const LodLight& l : in) {
        if (l.step < 254 && left_out(l, lgap[l.gap])) continue;
        // Then exactly, with as few of the places as it takes.
        const Seen cam = see(v.x - l.x, v.y - l.y, v.z - l.z, v.alpha), s = v.round ? see(v.mid.x - l.x, v.mid.y - l.y, v.mid.z - l.z, v.alpha) : cam;
        Seen also[FarView::kMaxAlso];
        int seen = 0;  // of `also`
        auto place = [&](int i) -> const Seen& {
            for (; seen <= i; ++seen) also[seen] = see(v.also[seen].x - l.x, v.also[seen].y - l.y, v.also[seen].z - l.z, v.alpha);
            return also[i];
        };
        float w = 1, stands = 0;
        if (l.step < 254) {
            // Kept if it is wanted from any of the places, and as strong as where it stands for the fewest others.
            const float th = l.dir * (3.14159265f / 256.0f), sth = std::sin(th), cth = std::cos(th);
            w = 0; stands = 1e9f;
            for (int i = v.round ? 0 : -1; i < v.n_also && (w < 1 || stands > 0); ++i) {
                const Seen& t = i < 0 ? s : place(i);
                const Need n = street_need(t.across, t.graze, t.sx * sth - t.sz * cth, rows_at(t.d, v.rows));
                if (n.on <= 0) { w = 1; stands = 0; break; }
                const float R = n.r + lrow[l.road & 3];
                const float w1 = 1 - n.on * (1 - std::clamp(l.step - n.s, 0.0f, 1.0f));
                const float w2 = l.gap == 255 ? 1.0f : 1 - n.on * (1 - std::clamp(1.0f + 2.0f * (lgap[l.gap] - R), 0.0f, 1.0f));
                w = std::max(w, w1 * w2);
                // Lamps it stands for: the ones left out along its street, and the streets left out beside it.
                const float beside = std::max(0.0f, R - lgap[l.block]);
                const float stood = (std::max(0.0f, n.s + std::log2(lamps::kLampStepM / kLampGapM)) + beside) * n.on;
                stands = std::min(stands, stood);
            }
            if (w < kWanted) continue;
        }
        LodLight q = l;
        float stronger = 0;   // far strength / near strength, if the piece holds both
        float share = 1;      // how much of the light its street shows is left, against X-Plane's own lamps
        if (l.cls == kClsStreet || l.cls == kClsMotorway) {
            // (Seen steeply from high up, around the end of X-Plane's ground light, all lamps stay: they make up for it there. From any of
            // the places, so that none is missing when the camera swings.)
            float lit = 0;
            if (l.road < 2)
                for (int i = v.round ? 0 : -1; i < v.n_also && lit < 1; ++i) {
                    const Seen& t = i < 0 ? cam : place(i);
                    if (t.down < 0.08f || t.d < 0.45 * v.ground_mid) continue;
                    lit = std::max(lit, std::clamp((glow_far(t.d, t.down, v.ground_mid) - 1.0f) / 1.5f, 0.0f, 1.0f) * smooth(0.45f, 0.8f, (float)(t.d / v.ground_mid)));
                }
            if (!own_light(q, std::max(s.d, kNearLook), kHidden * (1 - lit), 1, &share)) continue;
        }
        if (l.step < 254 && (l.cls == kClsStreet || l.cls == kClsMotorway)) {  // not car parks: X-Plane has none there
            const float part = kGlowByRoad[l.road & 3];
            const bool both = v.states == (kGlowNear | kGlowFar);
            if (both && v.n_also > 0) place(v.n_also - 1);
            const Glow g = glow_at(v, cam, also);
            const float a = cd_for(1.0f + part * (g.near_t - 1.0f)), b = cd_for(1.0f + part * (g.near_t - 1.0f + (g.far_t - g.near_t) / share));
            if (both) { q.cd *= a; stronger = b / a; }
            else q.cd *= v.states == kGlowNear ? a : v.states == kGlowFar ? b : a * std::pow(b / a, glow_share(cam.d, v.ground_mid));
        }
        // Real lamps: side street 1 : main road 2.2 : motorway 5 (lumens, docs/05). X-Plane's are 1 : 1.3 : 1.9, and ours
        // match those where they take over close by; the real ratio comes in over the distance.
        if (l.cls == kClsStreet || l.cls == kClsMotorway) q.cd *= 1.0f + (kRealByRoad[l.road & 3] - 1.0f) * smooth(6000.0f, 40000.0f, (float)s.d);
        // A little more of what it stands for far out, where the glow at the horizon is all there is to see.
        const float power = v.power + 0.25f * smooth(40000.0f, 110000.0f, (float)s.d);
        q.cd *= ease(s);
        if (v.flat > 0) {
            const Seen f = see(v.flat_at.x - l.x, v.flat_at.y - l.y, v.flat_at.z - l.z, v.alpha);
            q.cd *= std::pow(v.flat * flat_share(f.d, f.down, v.wide), kSpotPower);  // (it is about lamps that fall on one pixel)
        }
        if (w < 1 || stands > 0) q.cd *= std::exp2(stands * power) * std::pow(w, 1.8f);  // 1.8: X-Plane's dots go with intensity^0.55
        // Colour: X-Plane's own near its lamps, further out the region's real mix (docs/05): Paris from a plane is gold, with a few
        // white spots. (Until 2.0 a quarter of it at most, and nearly all lamps were white.) And some of the haze's reddening taken
        // back (measured on four screenshots, docs/07).
        region_color(q, 0.8f + 0.12f * smooth(3500.0f, 9000.0f, (float)s.d));
        float c[3] = {q.r, q.g, q.b};
        const float h = 0.3f * v.unhaze * (float)std::min(1.0, s.d / 100000.0);
        const float top = std::max({c[0], c[1], c[2]});  // white at most: never bluer than the lamp is
        c[1] = std::min(top, c[1] * std::exp(h / 2.7f));
        c[2] = std::min(top, c[2] * std::exp(h / 1.05f));
        const float m = std::max({c[0], c[1], c[2], 1e-3f});
        q.r = c[0] / m; q.g = c[1] / m; q.b = c[2] / m;
        q.cd_far = q.cd * stronger;
        out.push_back(q);
    }
}

void even_out(std::vector<LodLight>& ls, int on) {
    double all = 0, lit = 0;
    for (const LodLight& l : ls) {
        const double x = std::pow(std::max(l.cd, 0.0f), 1 / kSpotPower);
        all += x;
        if (off_turn(l) / 2 >= 8 - on) lit += x;
    }
    if (lit <= 0) return;
    const float k = std::pow((float)std::clamp(all * part_on(16 - 2 * on) / lit, 0.7, 1.4), kSpotPower);
    for (LodLight& l : ls) { l.cd *= k; l.cd_far *= k; }
}

void even_corners(std::vector<LodLight>& ls, const float box[4], const float share[4], int fine, const FarView::At& eye, float wide) {
    double all[4] = {}, lit[4] = {}, sum = 0, has = 0;
    std::vector<uint8_t> at(ls.size());
    for (size_t i = 0; i < ls.size(); ++i) {
        const LodLight& l = ls[i];
        const int k = at[i] = (uint8_t)glow_corner(l, box);
        const double x = std::pow(std::max(l.cd, 0.0f), 1 / kSpotPower);
        const Seen s = see(eye.x - l.x, eye.y - l.y, eye.z - l.z, 1);
        all[k] += x * flat_share(s.d, s.down, wide);
        if (!off_at(off_turn(l), share[k], fine)) lit[k] += x;
    }
    double by[4];
    for (int k = 0; k < 4; ++k) {
        by[k] = lit[k] > 0 ? std::clamp(all[k] / lit[k], 0.6, 1.6) : 1;
        sum += all[k]; has += lit[k] * by[k];
    }
    const double rest = has > 0 ? std::clamp(sum / has, 0.8, 1.25) : 1;  // (corners where all of the few lamps are off)
    for (size_t i = 0; i < ls.size(); ++i) { const float k = std::pow((float)(by[at[i]] * rest), kSpotPower); ls[i].cd *= k; ls[i].cd_far *= k; }
}

void share_spots(std::vector<LodLight>& ls, const SpotView& v) {
    const size_t n = ls.size();
    if (n < 2 || v.n == 0 || v.spot <= 0) return;
    // Each lamp's place on the screen, in spots, from every eye: on a plane that looks at the middle of the piece.
    const int E = v.n;
    geo::Vec3 mid{0, 0, 0};
    for (const LodLight& l : ls) mid = mid + geo::Vec3{l.x, l.y, l.z};
    mid = mid * (1.0 / n);
    std::vector<float> at(n * E * 2);
    for (int e = 0; e < E; ++e) {
        const float ex = v.eye[e].x, ey = v.eye[e].y, ez = v.eye[e].z;
        double fx = mid.x - ex, fz = mid.z - ez;
        const double g = std::max(1.0, std::hypot(fx, fz));
        const float c = (float)(fx / g), s = (float)(fz / g);  // level direction to the piece
        double fy = mid.y - ey;
        const double d = std::max(1.0, std::hypot(g, fy));
        const float up = (float)(g / d), down = (float)(fy / d);
        for (size_t i = 0; i < n; ++i) {
            const float x = ls[i].x - ex, y = ls[i].y - ey, z = ls[i].z - ez;
            const float k = 1.0f / (std::sqrt(x * x + y * y + z * z) * v.spot + 1e-9f);
            at[(i * E + e) * 2] = (z * c - x * s) * k;
            at[(i * E + e) * 2 + 1] = (y * up - (x * c + z * s) * down) * k;
        }
    }
    // The most important first: motorways, main roads, side streets; of those the lamps far_lights would keep longest.
    auto rank = [](const LodLight& l) {
        const bool lamp = l.cls == kClsStreet || l.cls == kClsMotorway;
        return (uint32_t)lamp << 17 | (uint32_t)(l.road & 3) << 15 | (uint32_t)(l.gap / 12) << 9 | (uint32_t)std::min<int>(l.step, 15) << 4;
    };
    std::vector<uint64_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = (uint64_t)(0xFFFFFFFFu - rank(ls[i])) << 32 | i;
    std::sort(order.begin(), order.end());
    size_t slots = 16;
    while (slots < 2 * n) slots *= 2;
    std::vector<int32_t> head(slots, -1), next(n, -1);  // kept lamps by their square on the first eye's screen
    auto slot = [&](int x, int y) { uint32_t h = (uint32_t)x * 0x9E3779B1u ^ (uint32_t)y * 0x85EBCA77u; h ^= h >> 15; return h & (uint32_t)(slots - 1); };
    auto light = [](float cd) { return std::pow(std::max(cd, 0.0f), 1 / kSpotPower); };
    struct Sum { float own, near_l, far_l, r, g, b; bool two; };
    std::vector<Sum> sum(n);
    std::vector<uint32_t> kept;
    kept.reserve(n);
    for (uint64_t o : order) {
        const uint32_t i = (uint32_t)o;
        const LodLight& l = ls[i];
        const bool two = l.cd_far > 0;
        const float a = light(l.cd), b = two ? light(l.cd_far) : a;
        const float* p = &at[(size_t)i * E * 2];
        const int gx = (int)std::floor(p[0]), gy = (int)std::floor(p[1]);
        float best = 1;
        int32_t to = -1;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx)
            for (int32_t k = head[slot(gx + dx, gy + dy)]; k >= 0; k = next[k]) {
                if (sum[k].near_l + a > kSpotMost * sum[k].own) continue;
                const float* q = &at[(size_t)k * E * 2];
                float far2 = 0;
                for (int e = 0; e < E && far2 < best; ++e) { const float u = p[2 * e] - q[2 * e], w = p[2 * e + 1] - q[2 * e + 1]; far2 = std::max(far2, u * u + w * w); }
                if (far2 < best) { best = far2; to = k; }
            }
        if (to < 0) {
            const uint32_t s = slot(gx, gy);
            next[i] = head[s]; head[s] = (int32_t)i;
            sum[i] = {a, a, b, l.r * a, l.g * a, l.b * a, two};
            kept.push_back(i);
        } else {
            Sum& s = sum[to];
            s.near_l += a; s.far_l += b;
            s.r += l.r * a; s.g += l.g * a; s.b += l.b * a;
            s.two |= two;
        }
    }
    std::sort(kept.begin(), kept.end());
    size_t m = 0;
    for (uint32_t i : kept) {
        LodLight l = ls[i];
        const Sum& s = sum[i];
        if (s.near_l > s.own) {
            l.cd = std::pow(s.near_l, kSpotPower);
            l.cd_far = s.two ? std::pow(s.far_l, kSpotPower) : 0;
            const float top = std::max({s.r, s.g, s.b, 1e-6f});
            l.r = s.r / top; l.g = s.g / top; l.b = s.b / top;
        }
        ls[m++] = l;
    }
    ls.resize(m);
}

// Octaves left out along the street and beside it, for eight directions of a street.
constexpr int kDirs = 8;
struct Needs { float s[kDirs], r[kDirs]; };
static int all_needs(const FarView& v, Needs* out) {
    static const float base = std::log2(60.0f);  // the narrowest usual distance between streets
    const int first = v.round ? 1 : 0;
    for (int k = 0; k + first <= v.n_also; ++k) {
        const int a = k + first - 1;
        const Seen t = a >= 0 ? see(v.also[a].x, v.also[a].y, v.also[a].z, v.alpha) : see(v.x, v.y, v.z, v.alpha);
        const float rows = rows_at(t.d, v.rows);
        for (int i = 0; i < kDirs; ++i) {
            const Need n = street_need(t.across, t.graze, street_cos(t, i * (3.14159265f / kDirs)), rows);
            out[k].s[i] = std::max(0.0f, n.s) * n.on;
            out[k].r[i] = std::max(0.0f, n.r - base) * n.on;
        }
    }
    return v.n_also + 1 - first;
}
// What the best of `has` still lacks of the most demanding of `want`. Mean square over the directions: streets that run
// straight at the camera change fastest, but show it least.
static float lacks(const Needs* has, int nh, const Needs* want, int nw) {
    float most = 0;
    for (int w = 0; w < nw; ++w) {
        float best = 1e9f;
        for (int h = 0; h < nh && best > most; ++h) {
            float sum = 0;
            for (int i = 0; i < kDirs; ++i) {
                const float d = std::max({0.0f, has[h].s[i] - want[w].s[i], has[h].r[i] - want[w].r[i]});
                sum += d * d;
            }
            best = std::min(best, sum);
        }
        most = std::max(most, best);
    }
    return std::sqrt(most / kDirs);
}
float light_change(const FarView& written, const FarView& now) {
    if (written.states != kGlowFar) return 0;
    const Seen sa = see(written.x, written.y, written.z, written.alpha), sb = see(now.x, now.y, now.z, now.alpha);
    return std::fabs(std::log2(glow_far(sa.d, sa.down, written.ground_mid) / glow_far(sb.d, sb.down, now.ground_mid)));
}
ViewChange view_change(const FarView& written, const FarView& now) {
    Needs a[FarView::kMaxAlso + 1], b[FarView::kMaxAlso + 1];
    const int na = all_needs(written, a), nb = all_needs(now, b);
    ViewChange c{lacks(a, na, b, nb), lacks(b, nb, a, na), light_change(written, now)};
    if (!written.round) {  // the strengths go with the distance within about 8 km (kMostByRoad): written again before they are 2.5 times too strong
        auto at = [](const FarView& v) { return std::clamp(std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z), kNearLook, 8000.0); };
        c.light = std::max(c.light, kViewLight / 1.3f * (float)std::fabs(2 * std::log2(at(written) / at(now))));
    }
    return c;
}

static bool same(const LodLight& a, const LodLight& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.r == b.r && a.g == b.g && a.b == b.b && a.cd == b.cd && a.far_only == b.far_only && a.cls == b.cls && a.road == b.road &&
           a.dir == b.dir && a.step == b.step && a.gap == b.gap && a.block == b.block && a.pal == b.pal && a.rnd == b.rnd && a.cd_far == b.cd_far;
}
// The own lamps of p, whose places are rounded to `scale`, from those of the pieces it is folded into. While folding, `which` says where each
// lamp is, p.own and `out` what must come out, and `made` gets the picks; false if it can't be done.
static bool unfold(const PieceSrc& p, const PieceSrc::Folded& f, std::vector<LodLight>& out, const std::vector<uint16_t>* which = nullptr, uint16_t* made = nullptr) {
    const size_t n = out.size();
    std::vector<uint32_t> first(f.from.size() + 1, 0), at(n);  // each source's lamps in their order: their places in p
    auto source = [&](size_t i) { return which ? (size_t)(*which)[i] : (size_t)(f.picks[i] / 27); };
    for (size_t i = 0; i < n; ++i) if (source(i) >= f.from.size()) return false; else ++first[source(i) + 1];
    for (size_t k = 0; k < f.from.size(); ++k) first[k + 1] += first[k];
    {
        std::vector<uint32_t> next(first.begin(), first.end() - 1);
        for (size_t i = 0; i < n; ++i) at[next[source(i)]++] = (uint32_t)i;
    }
    // (The rule takes longer than a small piece's lamps, and there are only a few: one for each size of piece.)
    thread_local struct { double from_m = -1; KeepRule rule{0, 1, 1}; } rules[8];
    thread_local int turn = 0;
    size_t slot = 0;
    while (slot < 8 && rules[slot].from_m != f.from_m) ++slot;
    if (slot == 8) {
        slot = turn++ & 7;
        const QualitySpec finest = quality_spec(3);
        rules[slot].rule = KeepRule(f.from_m, finest.alpha, finest.rows);
        rules[slot].from_m = f.from_m;
    }
    const KeepRule rule = rules[slot].rule;  // a copy: own_lights below may come here again
    geo::Vec3 e, nn, u, e2, n2, u2;
    geo::enu_axes(p.lat, p.lon, e, nn, u);
    const geo::Vec3 O = geo::to_ecef(p.lat, p.lon, p.h), axis[3] = {e, u, nn * -1.0};
    const double scale = p.own.scale, step[3] = {1.0 / scale, 4.0, 1.0 / scale};
    std::vector<LodLight> has;  // a source's lamps, or only their kinds
    auto round_to = [](double v) { return (int)std::floor(std::clamp(v, -32767.0, 32767.0) + 0.5); };
    for (size_t k = 0; k < f.from.size(); ++k) {
        size_t next = first[k];
        const size_t end = first[k + 1];
        if (next == end) continue;
        const PieceSrc& q = *f.from[k];
        geo::enu_axes(q.lat, q.lon, e2, n2, u2);
        const geo::Vec3 d = geo::to_ecef(q.lat, q.lon, q.h) - O, own_axis[3] = {e2, u2, n2 * -1.0};
        double m[3][4];
        for (int a = 0; a < 3; ++a) {
            for (int b = 0; b < 3; ++b) m[a][b] = axis[a].dot(own_axis[b]) * step[a];
            m[a][3] = d.dot(axis[a]) * step[a];
        }
        const bool packed = !q.folded;
        if (packed) unpack_kinds(q.own, has);
        else has = own_lights(q);
        const size_t total = q.size();
        for (size_t i = 0; i < total; ++i) {
            LodLight l;
            if (packed) {
                const PackedLight& s = q.own.v[i];
                const LodLight& kind = has[s.kind | (q.own.more.empty() ? 0u : (uint32_t)q.own.more[i] << 8)];
                const struct { uint8_t step, gap, road; } of = {s.step, s.gap, kind.road};
                if (!rule.keep(of)) continue;
                l = kind;
                l.x = s.x * q.own.scale; l.y = s.y * 0.25f; l.z = s.z * q.own.scale;
                l.rnd = s.rnd; l.dir = s.dir; l.step = s.step; l.gap = s.gap; l.block = s.block;
            } else {
                l = has[i];
                if (!rule.keep(l)) continue;
            }
            if (next == end) return false;
            const size_t to = at[next++];
            int s[3];
            for (int a = 0; a < 3; ++a) s[a] = round_to(m[a][0] * l.x + m[a][1] * l.y + m[a][2] * l.z + m[a][3]);
            uint16_t pick;
            if (which) {
                const PackedLight& v = p.own.v[to];
                const int off[3] = {v.x - s[0] + 1, v.y - s[1] + 1, v.z - s[2] + 1};
                for (int o : off) if (o < 0 || o > 2) return false;
                made[to] = pick = (uint16_t)(k * 27 + off[2] * 9 + off[1] * 3 + off[0]);
            } else pick = f.picks[to];
            l.x = (s[0] + pick % 3 - 1) * p.own.scale; l.y = (s[1] + pick / 3 % 3 - 1) * 0.25f; l.z = (s[2] + pick / 9 % 3 - 1) * p.own.scale;
            if (!which) out[to] = l;
            else if (!same(l, out[to])) return false;
        }
        if (next != end) return false;
    }
    return true;
}
std::vector<LodLight> own_lights(const PieceSrc& p) {
    if (!p.folded) return unpack_lights(p.own);
    std::vector<LodLight> out(p.folded->picks.size());
    unfold(p, *p.folded, out);
    return out;
}
bool fold(PieceSrc& p, std::vector<std::shared_ptr<const PieceSrc>> from, const std::vector<uint16_t>& which, double from_m) {
    if (which.empty() || which.size() != p.own.size() || from.size() * 27 > 65536) return false;
    auto f = std::make_unique<PieceSrc::Folded>();
    f->from = std::move(from);
    f->from_m = from_m;
    f->picks.resize(which.size());
    std::vector<LodLight> out = unpack_lights(p.own);
    if (!unfold(p, *f, out, &which, f->picks.data())) return false;
    const float scale = p.own.scale;
    p.own = {};
    p.own.scale = scale;
    p.folded = std::move(f);
    return true;
}
std::vector<LodLight> piece_lights(const PieceSrc& p) {
    std::vector<LodLight> out = own_lights(p);
    if (p.parts.empty()) return out;
    geo::Vec3 e, n, u;
    geo::enu_axes(p.lat, p.lon, e, n, u);
    const geo::Vec3 O = geo::to_ecef(p.lat, p.lon, p.h);
    size_t total = out.size();
    for (const auto& q : p.parts) total += q->size();
    out.reserve(total);
    for (const auto& q : p.parts) {
        geo::Vec3 e2, n2, u2;
        geo::enu_axes(q->lat, q->lon, e2, n2, u2);
        const geo::Vec3 d = geo::to_ecef(q->lat, q->lon, q->h) - O;
        for (LodLight l : own_lights(*q)) {
            const geo::Vec3 v = d + e2 * l.x + u2 * l.y - n2 * l.z;
            l.x = (float)v.dot(e); l.y = (float)v.dot(u); l.z = (float)-v.dot(n);
            out.push_back(l);
        }
    }
    return out;
}

KeepRule::KeepRule(double d, float alpha, float rows) {
    for (int i = 0; i < 256; ++i) gap_[i] = lamps::gap_m((uint8_t)i);
    for (auto& r : min_gap_) for (float& g : r) g = 1e9f;
    for (double h : {300.0, 1500.0, 4000.0, 8000.0, 14000.0}) {
        if (h > d) break;
        const Seen s = see(std::sqrt(d * d - h * h), h - (d * d - h * h) / (2.0 * kEarthR), 0, alpha);
        for (int i = 0; i <= 16; ++i) {  // every direction a street can have
            const Need n = street_need(s.across, s.graze, std::cos(i * (3.14159265f / 32.0f)), rows_at(s.d, rows));
            for (int st = 0; st < 16; ++st) {
                if (n.on >= 1 && st - n.s <= 0.05f) continue;  // left out along the street
                for (int road = 0; road < 4; ++road)           // drawn from half an octave below the street spacing it needs
                    min_gap_[st][road] = std::min(min_gap_[st][road], n.on < 1 ? 0.0f : std::exp2(n.r + std::log2(kRowsByRoad[road]) - 0.5f));
            }
        }
    }
}

}  // namespace lg::spike
