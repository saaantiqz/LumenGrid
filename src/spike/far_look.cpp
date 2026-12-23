// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/far_look.h"

#include "common/geo.h"
#include "lamps/streets.h"

#include <algorithm>
#include <cmath>

namespace lg::spike {

// ---- a placed lamp as a light --------------------------------------------------------------------
// Candela by kind: residential, primary, highway, headlights, taillights, car park, house, junction mast,
// heritage lantern, Japanese security light. Where each number comes from: docs/05 and docs/07.
static const float kKindCd[lamps::kNumKinds] = {7500.0f, 19500.0f, 28300.0f, 4500.0f, 1800.0f, 14000.0f, 3500.0f, 26000.0f, 4500.0f, 3400.0f};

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
static const float kSideRgb[3] = {1.0f, 0.91f, 0.84f};  // mean colour of X-Plane's side-street lamps (LA, Paris: 0.95 0.87 0.80)
// What takes each class from its strength close by (side 9,700, main 15,600, motorway 22,600 cd at the default
// brightness) to 1 : 2.2 : 5.
static const float kRealByRoad[4] = {1.0f, 1.0f, 1.37f, 2.14f};
constexpr float kLampGapM = 30.0f;   // typical distance between lamps along a lit street, both sides together
constexpr float kMinGraze = 0.018f;  // near the horizon the ground is seen at almost no angle
constexpr double kEarthR = 6371000.0;
// Lamps `alpha` apart on screen, a little closer together far out, where haze takes most of their light: the last
// 100 km stay a soft glow instead of a few single dots. From high up the view is steeper and shows far more streets
// apart from each other: wider gaps there keep the number of lights about the same at every altitude.
static inline float across_m(double d, float alpha, double height) {
    const double q = d / 80000.0;
    return (float)(alpha * (1.0 + std::clamp(height, 0.0, 14000.0) / 5500.0) * d / std::sqrt(1.0 + q * q));
}
static inline float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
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
// The lit ground adds up to 2.5 x the lamp itself seen straight from above, less the flatter one looks.
float glow_far(double d, float down) { return glow_near(d, down) + 2.7f * down * smooth(0.08f, 0.4f, down); }
// A piece that holds both strengths covers all the places: its lamps are mixed from the two (LightFx::glow_dataref), so
// whatever lies between them can be shown without a new file.
struct Glow { float near_t, far_t; };
static Glow glow_at(const FarView& v, const Seen& s, const Seen* also) {
    Glow g{glow_near(s.d, s.down), glow_far(s.d, s.down)};
    if (v.states == (kGlowNear | kGlowFar))
        for (int i = 0; i < v.n_also; ++i) {
            g.near_t = std::min(g.near_t, glow_near(also[i].d, also[i].down));
            g.far_t = std::max(g.far_t, glow_far(also[i].d, also[i].down));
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

static float pull_from(double x, double y, double z) {
    const double r2 = x * x + z * z, d = std::sqrt(r2 + y * y), h = y + r2 / (2.0 * kEarthR);
    // All or nothing: it cannot be seen, so there is no need to let it come in slowly (each step would be a new file).
    return d > 5000.0 && d < 24000.0 && h > 1.0 ? std::min(0.05f, kWireLiftM / (float)h) : 0.0f;
}
float pull_for(const FarView& v) {
    float p = pull_from(v.x, v.y, v.z);
    for (int i = 0; i < v.n_also; ++i) p = std::max(p, pull_from(v.also[i].x, 0.2 * v.also[i].y, v.also[i].z));  // it may well come lower there
    return p;
}
bool pull_outdated(const FarView& now, float pull) {
    return pull < 0.5f * pull_from(now.x, now.y, now.z);  // wires would show again; too much does no harm and ends with the next file
}

void far_lights(const std::vector<LodLight>& in, const FarView& v, std::vector<LodLight>& out) {
    out.clear();
    out.reserve(in.size());
    float lgap[256], lrow[4];
    for (int i = 0; i < 256; ++i) lgap[i] = std::log2(lamps::gap_m((uint8_t)i));
    for (int i = 0; i < 4; ++i) lrow[i] = std::log2(kRowsByRoad[i]);
    for (const LodLight& l : in) {
        const Seen cam = see(v.x - l.x, v.y - l.y, v.z - l.z, v.alpha), s = v.round ? see(v.mid.x - l.x, v.mid.y - l.y, v.mid.z - l.z, v.alpha) : cam;
        Seen also[FarView::kMaxAlso];
        for (int i = 0; i < v.n_also; ++i) also[i] = see(v.also[i].x - l.x, v.also[i].y - l.y, v.also[i].z - l.z, v.alpha);
        LodLight q = l;
        float others = 0;  // share of this lamp's light that is really that of streets left out beside it
        float stronger = 0;   // far strength / near strength, if the piece holds both
        if (l.step < 254 && (l.cls == kClsStreet || l.cls == kClsMotorway)) {  // not car parks: X-Plane has none there
            const float part = kGlowByRoad[l.road & 3];
            const Glow g = glow_at(v, cam, also);
            const float a = cd_for(1.0f + part * (g.near_t - 1.0f)), b = cd_for(1.0f + part * (g.far_t - 1.0f));
            if (v.states == (kGlowNear | kGlowFar)) { q.cd *= a; stronger = b / a; }
            else q.cd *= v.states == kGlowNear ? a : v.states == kGlowFar ? b : a * std::pow(b / a, glow_share(cam.d, v.ground_mid));
        }
        // Real lamps: side street 1 : main road 2.2 : motorway 5 (lumens, docs/05). X-Plane's are 1 : 1.3 : 1.9, and ours
        // match those where they take over close by; the real ratio comes in over the distance.
        if (l.cls == kClsStreet || l.cls == kClsMotorway) q.cd *= 1.0f + (kRealByRoad[l.road & 3] - 1.0f) * smooth(6000.0f, 40000.0f, (float)s.d);
        if (l.step < 254) {
            // Kept if it is wanted from any of the places, and as strong as where it stands for the fewest others.
            const float th = l.dir * (3.14159265f / 256.0f);
            float w = 0, stands = 1e9f;
            for (int i = v.round ? 0 : -1; i < v.n_also && (w < 1 || stands > 0); ++i) {
                const Seen& t = i < 0 ? s : also[i];
                const Need n = street_need(t.across, t.graze, street_cos(t, th), rows_at(t.d, v.rows));
                if (n.on <= 0) { w = 1; stands = 0; others = 0; break; }
                const float R = n.r + lrow[l.road & 3];
                const float w1 = 1 - n.on * (1 - std::clamp(l.step - n.s, 0.0f, 1.0f));
                const float w2 = l.gap == 255 ? 1.0f : 1 - n.on * (1 - std::clamp(1.0f + 2.0f * (lgap[l.gap] - R), 0.0f, 1.0f));
                w = std::max(w, w1 * w2);
                // Lamps it stands for: the ones left out along its street, and the streets left out beside it.
                const float beside = std::max(0.0f, R - lgap[l.block]);
                const float stood = (std::max(0.0f, n.s + std::log2(lamps::kLampStepM / kLampGapM)) + beside) * n.on;
                if (stood < stands) { stands = stood; others = l.road >= 2 ? 1.0f - std::exp2(-beside * n.on) : 0.0f; }
            }
            if (w < 0.1f) continue;
            // A little more of it far out, where the glow at the horizon is all there is to see.
            const float power = v.power + 0.25f * smooth(40000.0f, 110000.0f, (float)s.d);
            if (w < 1 || stands > 0) q.cd *= std::exp2(stands * power) * std::pow(w, 1.8f);  // 1.8: X-Plane's dots go with intensity^0.55
        }
        // Colour: X-Plane's own near its lamps, with a light tint of the region's real mix (docs/05) that comes so
        // slowly that no distance looks like a border (half of it by 30 km turned Paris orange right there); and some of the
        // haze's reddening taken back (measured on four screenshots, docs/07).
        float c[3] = {q.r, q.g, q.b};
        if (l.pal != 255) {
            const float* own = lamp_color(l.pal);
            const float k = 0.25f * smooth(8000.0f, 80000.0f, (float)s.d);
            for (int i = 0; i < 3; ++i) c[i] += (own[i] - c[i]) * k;
        }
        // A main road carries the light of the side streets left out around it, so it takes on much of their colour too:
        // orange main roads alone made far cities more orange than near ones (Paris: 10 % orange light by 20 km, 50 % by 30).
        for (int i = 0; i < 3; ++i) c[i] += (kSideRgb[i] - c[i]) * 0.3f * others;
        const float h = v.unhaze * (float)std::min(1.0, s.d / 100000.0);
        const float top = std::max({c[0], c[1], c[2]});  // white at most: never bluer than the lamp is
        c[1] = std::min(top, c[1] * std::exp(h / 2.7f));
        c[2] = std::min(top, c[2] * std::exp(h / 1.05f));
        const float m = std::max({c[0], c[1], c[2], 1e-3f});
        q.r = c[0] / m; q.g = c[1] / m; q.b = c[2] / m;
        if (v.pull > 0) {  // nearer the camera, so a little less intensity for the same look
            const float k = 1.0f - v.pull;
            q.x *= k; q.y *= k; q.z *= k;
            q.cd *= k * k;
        }
        q.cd_far = q.cd * stronger;
        out.push_back(q);
    }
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
ViewChange view_change(const FarView& written, const FarView& now) {
    Needs a[FarView::kMaxAlso + 1], b[FarView::kMaxAlso + 1];
    const int na = all_needs(written, a), nb = all_needs(now, b);
    ViewChange c{lacks(a, na, b, nb), lacks(b, nb, a, na), 0};
    if (written.states == kGlowFar) {
        const Seen sa = see(written.x, written.y, written.z, written.alpha), sb = see(now.x, now.y, now.z, now.alpha);
        c.light = std::fabs(std::log2(glow_far(sa.d, sa.down) / glow_far(sb.d, sb.down)));
    }
    return c;
}

std::vector<LodLight> piece_lights(const PieceSrc& p) {
    std::vector<LodLight> out = unpack_lights(p.own);
    if (p.parts.empty()) return out;
    geo::Vec3 e, n, u;
    geo::enu_axes(p.lat, p.lon, e, n, u);
    const geo::Vec3 O = geo::to_ecef(p.lat, p.lon, p.h);
    size_t total = out.size();
    for (const auto& q : p.parts) total += q->own.size();
    out.reserve(total);
    for (const auto& q : p.parts) {
        geo::Vec3 e2, n2, u2;
        geo::enu_axes(q->lat, q->lon, e2, n2, u2);
        const geo::Vec3 d = geo::to_ecef(q->lat, q->lon, q->h) - O;
        for (LodLight l : unpack_lights(q->own)) {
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
