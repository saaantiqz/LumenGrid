// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/lamp_obj.h"

#include "common/png_write.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>

namespace lg::spike {

// Approximate blackbody/lamp chromaticities as linear sRGB, normalised to max channel = 1.
// HPS uses the same chromaticity as X-Plane's own sodium lights (lights.txt) for A/B matching.
const float kColorLin[kColors][3] = {
    {1.000f, 0.463f, 0.176f},  // HPS ~2050 K
    {1.000f, 0.705f, 0.420f},  // LED 3000 K
    {1.000f, 0.820f, 0.640f},  // LED 4000 K
};
const float kLevel[kLevels] = {0.85f, 0.95f, 1.05f, 1.15f};
static const float kColorCool[3] = {1.000f, 0.930f, 0.880f};  // LED ~5700 K, same scale as kColorLin
// Traffic seen from the air: a mix of halogen and LED headlights (warm white) and red tail lights.
static const float kColorHead[3] = {1.000f, 0.900f, 0.760f};
static const float kColorTail[3] = {1.000f, 0.070f, 0.035f};
static const float kColorHouse[3] = {1.000f, 0.620f, 0.300f};  // windows and porch lights, ~2700 K
static const float kColor2700[3] = {1.000f, 0.640f, 0.350f};   // LED 2700 K: lanterns, France's warm conversions
const float* lamp_color(int c) {
    return c == 3 ? kColorCool : c == 4 ? kColorHead : c == 5 ? kColorTail : c == 6 ? kColorHouse : c == 7 ? kColor2700 : kColorLin[c % kColors];
}

std::vector<Band> default_bands() {
    // radius = 0.6 mrad * far edge: ~1.2 px diameter at the far edge at 1080p / ~60 deg vertical FOV.
    // Lamps are 40 m apart, so no thinning is needed until a pixel is ~40 m wide (> ~40 km).
    // Band 0 ends where the hybrid mode hands over from B1 lights (kHybridSplit_m).
    return {{0, 2500, 1.5f, 0}, {2500, 7000, 4.2f, 0}, {7000, 20000, 12.0f, 0}, {20000, 60000, 36.0f, 1}};
}

float luminance_y(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

static float min_y() {
    float m = 1e9f;
    for (auto& c : kColorLin) m = std::min(m, luminance_y(c));
    return m;
}

double band_luminance(double intensity_cd, const Band& b) {
    // texel(c,l) = colour * (Ymin / Yc) * (level / level_max)  ->  every lamp has Y = Ymin * level/level_max
    // intensity = L * Y * area  =>  L = I * level_max * 2^thin / (area * Ymin)
    return intensity_cd * kLevel[kLevels - 1] * double(1 << b.thin_shift) / (octa_mean_area(b.radius_m) * min_y());
}

static uint8_t to_srgb8(float lin) {
    lin = std::clamp(lin, 0.0f, 1.0f);
    float s = lin <= 0.0031308f ? 12.92f * lin : 1.055f * std::pow(lin, 1.0f / 2.4f) - 0.055f;
    return (uint8_t)std::lround(s * 255.0f);
}

void palette_uv(int color, int level, float& s, float& t) {
    // 16x16 texture, 4x4-pixel cells: column = colour, row = level. Sample the cell centre.
    s = (color * 4 + 2) / 16.0f;
    t = (level * 4 + 2) / 16.0f;
}

bool write_palette_textures(const std::string& dir) {
    uint8_t lit[16 * 16 * 4] = {}, alb[16 * 16 * 4];
    float ymin = min_y();
    for (int c = 0; c < kColors; ++c)
        for (int l = 0; l < kLevels; ++l) {
            float k = ymin / luminance_y(kColorLin[c]) * kLevel[l] / kLevel[kLevels - 1];
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    // PNG rows go top-down; OBJ t=0 is the bottom of the image.
                    int py = 15 - (l * 4 + y), px = c * 4 + x;
                    uint8_t* p = &lit[(py * 16 + px) * 4];
                    for (int ch = 0; ch < 3; ++ch) p[ch] = to_srgb8(kColorLin[c][ch] * k);
                    p[3] = 255;
                }
        }
    for (int i = 0; i < 16 * 16; ++i) { alb[i * 4] = alb[i * 4 + 1] = alb[i * 4 + 2] = 0; alb[i * 4 + 3] = 255; }
    return write_png_rgba(dir + "lamp_lit.png", 16, 16, lit) && write_png_rgba(dir + "lamp_alb.png", 16, 16, alb);
}

bool write_b1_lights_obj(const std::string& path, const std::vector<ObjLamp>& lamps, double intensity_cd, float max_dist_m) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nPOINT_COUNTS 0 0 0 0\n\nATTR_LOD 0 %.0f\n", max_dist_m);
    for (const ObjLamp& l : lamps) {
        const float* c = kColorLin[l.color];
        // spot_params_bb_pm: R G B INTENSITY DX DY DZ WIDTH. Direction 0,0,0 width 1 = omnidirectional.
        std::fprintf(f, "LIGHT_PARAM spot_params_bb_pm %.2f %.2f %.2f %.3f %.3f %.3f %.0fcd 0 0 0 1\n", l.x, l.y, l.z, c[0], c[1], c[2],
                     intensity_cd * kLevel[l.level]);
    }
    return std::fclose(f) == 0;
}

bool write_lod_lights_obj(const std::string& path, const std::vector<LodLevel>& levels, const char* named_light) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nPOINT_COUNTS 0 0 0 0\n");
    for (const LodLevel& lv : levels) {
        std::fprintf(f, "\nATTR_LOD %.0f %.0f\n", lv.near_m, lv.far_m);
        for (const LodLight& l : lv.lights)
            if (named_light) std::fprintf(f, "LIGHT_NAMED %s %.1f %.1f %.1f\n", named_light, l.x, l.y, l.z);
            else std::fprintf(f, "LIGHT_PARAM spot_params_bb_pm %.1f %.1f %.1f %.3f %.3f %.3f %.0fcd 0 0 0 1\n", l.x, l.y, l.z, l.r, l.g, l.b, l.cd);
    }
    return std::fclose(f) == 0;
}

// A light's own random number: from the lamp itself (the same in every piece it is part of), or from its place.
static uint32_t pos_hash(const LodLight& l, uint32_t seed) {
    uint32_t h = l.step != 255 || l.rnd ? (l.rnd + 1u) * 0x9E3779B1u ^ seed * 0x85EBCA77u
                               : (uint32_t)(int32_t)std::lround(l.x * 4) * 0x9E3779B1u ^ ((uint32_t)(int32_t)std::lround(l.z * 4) + seed) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}

int dusk_group(const LodLight& l) { return (int)(pos_hash(l, 0x1234u) % kDuskGroups); }
// By switch-on group, so a dissolve and the glow need no more blocks than the glow alone. The values a piece gets are
// quarters: never equal to one of these.
float glow_on(const LodLight& l) { static const float on[kDuskGroups] = {0.375f, 0.875f, 0.125f, 0.625f}; return on[dusk_group(l)]; }
int off_turn(const LodLight& l) { return (int)(glow_on(l) * 4) * 4 + (int)(pos_hash(l, 14501u) & 3); }  // (of 60,000 numbers tried the one with the most even groups)
float part_on(int turns) {
    static const auto on = [] {
        std::array<float, 17> n{};
        LodLight l{};
        l.step = 0;
        for (int r = 0; r < 256; ++r) { l.rnd = (uint8_t)r; for (int k = off_turn(l); k >= 0; --k) n[k] += 1 / 256.0f; }
        return n;
    }();
    return on[std::clamp(turns, 0, 16)];
}
// Those that go off together, by their turn: which block of the dusk group, and from which value on (0: never).
static const struct { uint8_t block; float from; } kOffAt[3][16] = {
    {{0, 0.125f}, {0, 0.125f}, {0, 0.125f}, {0, 0.125f}, {0, 0.375f}, {0, 0.375f}, {0, 0.375f}, {0, 0.375f},
     {0, 0.5625f}, {0, 0.5625f}, {1, 0.6875f}, {1, 0.6875f}, {0, 0.78f}, {1, 0.84f}, {2, 0}, {2, 0}},
    {{0, 0.0625f}, {0, 0.0625f}, {1, 0.1875f}, {1, 0.1875f}, {0, 0.3125f}, {0, 0.3125f}, {1, 0.4375f}, {1, 0.4375f},
     {0, 0.531f}, {1, 0.594f}, {2, 0.656f}, {3, 0.719f}, {0, 0.78f}, {1, 0.84f}, {2, 0}, {2, 0}},
    {{0, 0.031f}, {1, 0.094f}, {2, 0.156f}, {3, 0.219f}, {0, 0.281f}, {1, 0.344f}, {2, 0.406f}, {3, 0.469f},
     {0, 0.531f}, {1, 0.594f}, {2, 0.656f}, {3, 0.719f}, {0, 0.78f}, {1, 0.84f}, {2, 0}, {2, 0}}};
bool off_at(int turn, float value, int fine) { const float from = kOffAt[fine][turn & 15].from; return from > 0 && -value >= from; }

bool write_lod_lights_obj_dusk(const std::string& path, const std::vector<LodLevel>& levels, const char* dusk_dataref) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nPOINT_COUNTS 0 0 0 0\n");
    for (const LodLevel& lv : levels) {
        std::fprintf(f, "\nATTR_LOD %.0f %.0f\n", lv.near_m, lv.far_m);
        for (int g = 0; g < kDuskGroups; ++g) {
            bool any = false;
            for (const LodLight& l : lv.lights) {
                if (dusk_group(l) != g) continue;
                if (!any) {
                    std::fprintf(f, "ANIM_begin\nANIM_hide -1 %.4f %s\n", (g + 0.5) / kDuskGroups, dusk_dataref);
                    any = true;
                }
                float drift = 1.0f + ((pos_hash(l, 0xC0105u) & 1023) / 1023.0f - 0.5f) * 0.08f;  // +-4 % on green/blue
                std::fprintf(f, "LIGHT_PARAM spot_params_bb_pm %.1f %.1f %.1f %.3f %.3f %.3f %.0fcd 0 0 0 1\n", l.x, l.y, l.z, l.r,
                             std::min(1.0f, l.g * drift), std::min(1.0f, l.b * drift), l.cd);
            }
            if (any) std::fprintf(f, "ANIM_end\n");
        }
    }
    return std::fclose(f) == 0;
}

// Failing lamps are 1 in 300: too few for the lamp's own random byte, and only drawn up close, in one piece.
static uint32_t place_hash(LodLight l, uint32_t seed) { l.step = 255; l.rnd = 0; return pos_hash(l, seed); }

static float unit(uint32_t h) { return (h >> 8) * (1.0f / 16777216.0f); }
int glow_corner(const LodLight& l, const float box[4]) {
    const float u = (l.x - box[0]) / (box[1] - box[0]), v = (l.z - box[2]) / (box[3] - box[2]);
    return (unit(pos_hash(l, 0x610Au)) < u ? 1 : 0) + (unit(pos_hash(l, 0x610Bu)) < v ? 2 : 0);
}
// Whether the ~3 km district (0.027 deg) a light is in goes dark, from the piece's origin: the same in every piece and level.
static bool district_dark(const LodLight& l, const LightFx& fx) {
    const double kx = 111320.0 * std::cos(fx.lat0 * 0.017453292519943295);
    const double lat = fx.lat0 - l.z / 110540.0, lon = fx.lon0 + l.x / kx;
    const int32_t di = (int32_t)std::floor(lat / 0.027), dj = (int32_t)std::floor(lon * std::cos(std::floor(lat) * 0.017453292519943295) / 0.027);
    uint32_t h = (uint32_t)di * 0x9E3779B1u ^ ((uint32_t)dj + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return unit(h) < fx.night_off;
}
static bool is_tail(const LodLight& l) { return l.cls == kClsTraffic || l.cls == kClsHouse || l.g < 0.2f; }  // traffic and house light are not lamps: no flicker, no dimming
// Late at night: 0 as in the evening, 1 off, 2 dimmed.
static int night_mode(const LodLight& l, const LightFx& fx) {
    const bool tail = is_tail(l), led = !tail && l.b >= 0.3f;
    if ((l.cls == kClsTraffic || l.cls == kClsHouse) && unit(pos_hash(l, 0x7A0Fu)) < fx.cls_night_off[l.cls]) return 1;
    if (!tail && l.cls == kClsMotorway && fx.hwy_off > 0 && unit(pos_hash(l, 0x4A0Fu)) < fx.hwy_off) return 1;
    if (!tail && l.cls == kClsStreet && fx.night_off > 0 && (l.step != 255 ? l.road < 2 : l.cd < 13000.0f) && district_dark(l, fx) &&
        (fx.night_half >= 1 || unit(pos_hash(l, 0x0FF5u)) < fx.night_half))
        return 1;  // side-street lamps in a district that switches off
    return led && unit(pos_hash(l, 0xD1A1u)) < fx.night_dim ? 2 : 0;
}
void night_lights(std::vector<LodLight>& lights, const LightFx& fx, bool late) {
    if (!late) return;
    size_t n = 0;
    for (LodLight& l : lights) {
        const int mode = night_mode(l, fx);
        if (mode == 1) continue;
        if (mode == 2) { l.cd *= fx.dim_factor; l.cd_far *= fx.dim_factor; }
        lights[n++] = l;
    }
    lights.resize(n);
}

namespace {
// Text for an object file, put together in memory and written in one go. Hundreds of files are written on the way into a big
// city, and printf took two thirds of that time. The same text as printf writes, and never a decimal comma.
class ObjText {
public:
    explicit ObjText(size_t bytes) { s_.reserve(bytes); }
    ObjText& operator<<(const char* t) { s_ += t; return *this; }
    void num(float v, int decimals) {  // exact: a float times 1000 fits a double
        static constexpr double k10[] = {1, 10, 100, 1000, 10000};
        const double x = std::nearbyint(std::fabs((double)v) * k10[decimals]);
        if (!(x < 1e15)) { s_ += '0'; return; }  // not a number, or far off the world
        uint64_t n = (uint64_t)x;
        char b[32];
        char* p = b + sizeof b;
        for (int i = 0; i < decimals; ++i) { *--p = (char)('0' + n % 10); n /= 10; }
        if (decimals) *--p = '.';
        do { *--p = (char)('0' + n % 10); n /= 10; } while (n);
        if (std::signbit(v)) *--p = '-';
        s_.append(p, (size_t)(b + sizeof b - p));
    }
    bool write(const std::string& path) const {
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        std::setvbuf(f, nullptr, _IONBF, 0);
        const bool all = std::fwrite(s_.data(), 1, s_.size(), f) == s_.size();
        return (std::fclose(f) == 0) && all;
    }
private:
    std::string s_;
};
}  // namespace

bool write_lights_fx(const std::string& path, const std::vector<LodLevel>& levels, const LightFx& fx, FxCounts* counts) {
    size_t total = 0;
    for (const LodLevel& lv : levels) total += lv.lights.size();
    ObjText f(total * 150 + 4096);
    FxCounts cnt;
    // Lights go into blocks that are switched together. Key, in this order: dusk group, night mode (0 always, 1 off at night,
    // 2 shown by day/evening only, 3 shown at night only), flicker phase bucket (-1 none), glow (0: one strength; 1-4 near,
    // 5-8 far strength, by corner; 9-12: one strength, but some go off: LightFx::thin). And first of all the
    // part of the dusk group that goes off together (off_turn).
    bool pairs = false;  // lamps in two strengths: with them those of one are written twice too, or they took blocks of their own
    for (const LodLevel& lv : levels) for (const LodLight& l : lv.lights) if (l.cd_far > 0) { pairs = true; break; }
    struct Item { uint32_t key; uint32_t light; float g, b, cd; };
    std::vector<Item> items;
    // X-Plane requires the first LOD to start at 0 and otherwise treats it as starting at 0 (the lights then
    // drew right on top of X-Plane's own lamps up close). A near gap is filled with one invisible, degenerate
    // triangle, so the lights really start at near_m.
    const bool lead = !levels.empty() && levels.front().near_m > 0;
    f << "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nPOINT_COUNTS " << (lead ? "3 0 0 3\n" : "0 0 0 0\n");
    if (lead) {
        f << "VT 0 0 0 0 1 0 0 0\nVT 0 0 0 0 1 0 0 0\nVT 0 0 0 0 1 0 0 0\nIDX 0\nIDX 0\nIDX 0\n\nATTR_LOD 0 ";
        f.num(levels.front().near_m, 0);
        f << "\nTRIS 0 3\n";
    }
    bool reach = fx.reach != nullptr;
    for (const LodLevel& lv : levels) {
        items.clear();
        items.reserve(lv.lights.size() + lv.lights.size() / 4);
        for (uint32_t li = 0; li < lv.lights.size(); ++li) {
            const LodLight& l = lv.lights[li];
            const int g = fx.dusk_dataref ? dusk_group(l) : 0;
            const float drift = 1.0f + ((pos_hash(l, 0xC0105u) & 1023) / 1023.0f - 0.5f) * 0.08f;
            const float green = std::min(1.0f, l.g * drift), blue = std::min(1.0f, l.b * drift);
            const bool tail = is_tail(l), sodium = l.b < 0.3f && !tail;
            const bool two = fx.glow_dataref[0] && (l.cd_far > 0 || (fx.thin && pairs));
            const int corner = two || (fx.thin && fx.glow_dataref[0]) ? (two ? 1 : 9) + glow_corner(l, fx.box) : 0;
            int flick = -1;
            if (!tail && fx.flicker && fx.flicker_dataref && unit(place_hash(l, 0xF11Cu)) < (sodium ? 1.0f / 300 : 1.0f / 1000)) {
                flick = (int)(unit(pos_hash(l, 0xF4A5u)) * 14);  // phase in steps of 0.05 over 0..0.7
                ++cnt.flicker;
            }
            auto put = [&](int mode, float k) {
                const uint32_t together = fx.off_dataref ? (uint32_t)off_turn(l) >> 1 & 1 : fx.thin && corner ? kOffAt[fx.fine][off_turn(l)].block : 0u;
                const uint32_t key = ((uint32_t)g << 16) | ((uint32_t)mode << 12) | ((uint32_t)(flick + 1) << 4) | (uint32_t)corner;
                items.push_back({together << 24 | key, li, green, blue, l.cd * k});
                if (two) items.push_back({key + 4, li, green, blue, (l.cd_far > 0 ? l.cd_far : l.cd) * k});
            };
            const int mode = fx.night_dataref || fx.night_state >= 0 ? night_mode(l, fx) : 0;
            if (fx.night_state >= 0) {  // one state in the file: no hidden copies, no night animation
                ++cnt.lights;
                if (mode == 1) { ++cnt.night_off; if (fx.night_state == 1) continue; }
                if (mode == 2) ++cnt.dimmed;
                put(0, mode == 2 && fx.night_state == 1 ? fx.dim_factor : 1.0f);
                continue;
            }
            put(mode, 1);
            ++cnt.lights;
            if (mode == 1) ++cnt.night_off;
            if (mode == 2) {
                put(3, fx.dim_factor);
                ++cnt.dimmed;
            }
        }
        std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.key < b.key; });
        f << "\nATTR_LOD ";
        f.num(lv.near_m, 0);
        f << " ";
        f.num(lv.far_m, 0);
        f << "\n";
        auto hide = [&](float from, int d1, float to, int d2, const char* dataref) {
            f << "ANIM_hide ";
            f.num(from, d1);
            f << " ";
            f.num(to, d2);
            f << " " << dataref << "\n";
        };
        for (size_t i = 0; i < items.size();) {
            const uint32_t key = items[i].key;
            const int g = (int)(key >> 16) & 255, mode = (int)(key >> 12) & 15, flick = (int)((key >> 4) & 255) - 1, glow = (int)(key & 15);
            int depth = 0;
            auto begin = [&] { f << "ANIM_begin\n"; ++depth; };
            if (fx.dusk_dataref) {
                const float on = (g + 0.5f) / kDuskGroups;
                begin();
                hide(-1, 0, on, 4, fx.dusk_dataref);
                hide((float)kLeaving + on, 4, 9, 0, fx.dusk_dataref);
            }
            if (fx.off_dataref) {
                if (!depth) begin();
                hide((off_turn(lv.lights[items[i].light]) / 2 + 0.5f) / 8, 4, 9, 0, fx.off_dataref);
            }
            if (mode == 1 || mode == 2) { begin(); hide(0.5f, 1, 9, 0, fx.night_dataref); }
            if (mode == 3) { begin(); hide(-9, 0, 0.5f, 1, fx.night_dataref); }
            if (flick >= 0) { begin(); hide(flick * 0.05f, 3, flick * 0.05f + 0.3f, 3, fx.flicker_dataref); }
            if (glow) {
                const float on = glow_on(lv.lights[items[i].light]);  // the same for the whole switch-on group
                begin();
                const char* value = fx.glow_dataref[(glow - 1) & 3];
                if (glow > 4 && glow < 9) hide(-9, 0, on, 3, value);
                else {
                    if (glow <= 4) hide(on, 3, 9, 0, value);
                    if (const float from = kOffAt[fx.fine][off_turn(lv.lights[items[i].light])].from; fx.thin && from > 0) hide(-9, 0, -from, 4, value);
                }
            }
            if (reach) {
                f << "LIGHT_PARAM spot_params_bb_pm ";
                for (int k = 0; k < 3; ++k) { f.num(fx.reach[k], 0); f << " "; }
                f << "0.01 0.01 0.01 1cd 0 0 0 1\n";
                reach = false;
            }
            for (; i < items.size() && items[i].key == key; ++i) {
                const Item& it = items[i];
                const LodLight& l = lv.lights[it.light];
                f << "LIGHT_PARAM spot_params_bb_pm ";
                f.num(l.x, 1);
                f << " ";
                f.num(l.y, 1);
                f << " ";
                f.num(l.z, 1);
                f << " ";
                f.num(l.r, 3);
                f << " ";
                f.num(it.g, 3);
                f << " ";
                f.num(it.b, 3);
                f << " ";
                f.num(it.cd * fx.cd_scale, 0);
                if (fx.aim) {
                    // Width: the omni share of a directional billboard. Interpolated by warmth (blue channel) so
                    // mixed colours land in between.
                    f << "cd 0 1 0 ";
                    f.num(0.25f + 0.45f * std::clamp((0.42f - it.b) / 0.24f, 0.0f, 1.0f), 2);
                    f << "\n";
                } else
                    f << "cd 0 0 0 1\n";
            }
            while (depth--) f << "ANIM_end\n";
        }
    }
    if (counts) *counts = cnt;
    return f.write(path);
}

static_assert(sizeof(PackedLight) == 12, "packed light is 12 bytes");
PackedLights pack_lights(const std::vector<LodLight>& in) {
    PackedLights p;
    float ext = 0;
    for (const LodLight& l : in) ext = std::max({ext, std::fabs(l.x), std::fabs(l.z)});
    p.scale = std::max(0.002f, ext / 32000.0f);
    p.v.reserve(in.size());
    std::unordered_map<uint64_t, uint32_t> known;
    struct { uint64_t kind = ~0ull; uint32_t n = 0; } last[256];  // the same few come again and again
    struct { float cd = -1; uint8_t step = 0; } last_cd[64];
    auto q16 = [](float v) { return (int16_t)std::clamp((long)std::lround(v), -32767L, 32767L); };
    auto c8 = [](float v) { return (uint8_t)std::clamp((long)std::lround(v * 255.0f), 0L, 255L); };
    for (const LodLight& l : in) {
        PackedKind k{};
        k.r = c8(l.r); k.g = c8(l.g); k.b = c8(l.b);
        k.flags = (uint8_t)((l.far_only ? 1 : 0) | ((l.cls & 3) << 1) | (l.road & 3) << 3 | (l.pal & 7) << 5);
        uint32_t bits;
        std::memcpy(&bits, &l.cd, 4);
        auto& c = last_cd[(bits * 0x9E3779B1u) >> 26];
        if (c.cd != l.cd) c = {l.cd, (uint8_t)std::clamp((long)std::lround(std::log2(std::max(16.0f, l.cd) / 16.0f) * 16.0f), 0L, 255L)};  // 16 cd .. 1 million
        k.cd = c.step;
        const uint64_t kind = (uint64_t)k.r << 32 | (uint32_t)k.g << 24 | (uint32_t)k.b << 16 | (uint32_t)k.flags << 8 | k.cd;
        auto& seen = last[(kind * 0x9E3779B97F4A7C15ull) >> 56];
        if (seen.kind != kind) { seen.kind = kind; seen.n = std::min(65535u, known.emplace(kind, (uint32_t)known.size()).first->second); }
        const uint32_t n = seen.n;
        if (n == p.kinds.size()) p.kinds.push_back(k);
        if (n > 255 && p.more.empty()) { p.more.reserve(in.size()); p.more.resize(p.v.size(), 0); }
        if (!p.more.empty()) p.more.push_back((uint8_t)(n >> 8));
        PackedLight q{};
        q.x = q16(l.x / p.scale);
        q.y = q16(l.y * 4.0f);
        q.z = q16(l.z / p.scale);
        q.kind = (uint8_t)n;
        q.rnd = l.rnd;
        q.dir = l.dir; q.step = l.step; q.gap = l.gap; q.block = l.block;
        p.v.push_back(q);
    }
    p.kinds.shrink_to_fit();
    return p;
}
void unpack_kinds(const PackedLights& p, std::vector<LodLight>& out) {
    static const std::array<float, 256> cd = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) t[i] = 16.0f * std::exp2(i / 16.0f);
        return t;
    }();
    out.clear();
    for (const PackedKind& k : p.kinds) {
        LodLight l{};
        l.r = k.r / 255.0f; l.g = k.g / 255.0f; l.b = k.b / 255.0f;
        l.cd = cd[k.cd];
        l.far_only = (uint8_t)(k.flags & 1); l.cls = (uint8_t)((k.flags >> 1) & 3); l.road = (uint8_t)((k.flags >> 3) & 3); l.pal = (uint8_t)(k.flags >> 5);
        out.push_back(l);
    }
}
std::vector<LodLight> unpack_lights(const PackedLights& p) {
    std::vector<LodLight> kinds, out;
    unpack_kinds(p, kinds);
    out.reserve(p.v.size());
    for (size_t i = 0; i < p.v.size(); ++i) {
        const PackedLight& q = p.v[i];
        LodLight l = kinds[q.kind | (p.more.empty() ? 0u : (uint32_t)p.more[i] << 8)];
        l.x = q.x * p.scale; l.y = q.y * 0.25f; l.z = q.z * p.scale;
        l.rnd = q.rnd; l.dir = q.dir; l.step = q.step; l.gap = q.gap; l.block = q.block;
        out.push_back(l);
    }
    return out;
}

// ---- far carpet ---------------------------------------------------------------------------------
// Colour axis: X-Plane-matched sodium -> LED 3000 K -> LED 4000 K, parameterised by the green channel
// (red is always 1 after max-normalisation); blue follows piecewise-linearly.
static void carpet_hue_color(int h, float out[3]) {
    const float g0 = kColorLin[0][1], g2 = kColorLin[2][1];
    float g = g0 + (g2 - g0) * h / float(kCarpetHues - 1);
    const float* a = kColorLin[0];
    const float* b = kColorLin[1];
    if (g > kColorLin[1][1]) { a = kColorLin[1]; b = kColorLin[2]; }
    float t = (g - a[1]) / (b[1] - a[1]);
    out[0] = 1.0f;
    out[1] = g;
    out[2] = a[2] + (b[2] - a[2]) * t;
}
static float carpet_level_value(int l) { return (float)std::pow(2.0, (l - (kCarpetLevels - 1)) / 4.0); }
static float carpet_y_ref() { return luminance_y(kColorLin[0]); }  // dimmest hue's Y: every texel <= 1

bool write_carpet_texture(const std::string& dir) {
    const int W = kCarpetHues * 2, H = kCarpetLevels * 2;
    std::vector<uint8_t> px(W * H * 4);
    for (int h = 0; h < kCarpetHues; ++h) {
        float c[3];
        carpet_hue_color(h, c);
        float k = carpet_y_ref() / luminance_y(c);
        for (int l = 0; l < kCarpetLevels; ++l) {
            float v = carpet_level_value(l) * k;
            for (int y = 0; y < 2; ++y)
                for (int x = 0; x < 2; ++x) {
                    int py = H - 1 - (l * 2 + y), pxl = h * 2 + x;  // PNG top-down, OBJ t=0 at the bottom
                    uint8_t* p = &px[(py * W + pxl) * 4];
                    for (int ch = 0; ch < 3; ++ch) p[ch] = to_srgb8(c[ch] * v);
                    p[3] = 255;
                }
        }
    }
    return write_png_rgba(dir + "carpet_lit.png", W, H, px.data());
}

void carpet_cell(const LodLight& l, int& hue, int& level, double& extra_scale) {
    const float g0 = kColorLin[0][1], g2 = kColorLin[2][1];
    float g = l.g / std::max(l.r, 1e-6f);
    hue = std::clamp((int)std::lround((g - g0) / (g2 - g0) * (kCarpetHues - 1)), 0, kCarpetHues - 1);
    // Y of the light in "texel units": the texture holds Y = y_ref * value, so value = cd / ref.
    double v = l.cd / kCarpetRefCd;
    extra_scale = 1.0;
    if (v > 1.0) { extra_scale = v; v = 1.0; }
    level = std::clamp((int)std::lround((kCarpetLevels - 1) + 4.0 * std::log2(std::max(v, 1e-9))), 0, kCarpetLevels - 1);
}

double carpet_luminance(float radius_m) {
    // texel value 1 (level 31) must give kCarpetRefCd: L * y_ref * area = I  ->  L = I / (y_ref * area)
    return kCarpetRefCd * kCarpetHeadroom / (carpet_y_ref() * octa_mean_area(radius_m));
}

bool write_carpet_obj(const std::string& path, const std::vector<LodLight>& lights, float radius_m, const char* gain_dataref) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t nvt = lights.size() * 6, nidx = lights.size() * 24;
    std::fprintf(f, "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nTEXTURE_LIT carpet_lit.png\nGLOBAL_luminance %.0f\nGLOBAL_no_shadow\n", carpet_luminance(radius_m));
    std::fprintf(f, "POINT_COUNTS %zu 0 0 %zu\n\n", nvt, nidx);
    static const float d[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const LodLight& l : lights) {
        int hue, level;
        double extra;
        carpet_cell(l, hue, level, extra);
        float r = radius_m * (float)std::sqrt(extra);  // brighter than the top level: bigger dot, same luminance
        float s = (hue * 2 + 1) / float(kCarpetHues * 2), t = (level * 2 + 1) / float(kCarpetLevels * 2);
        const float cy = l.y + r;  // lower tip at lamp height
        for (auto& v : d)
            std::fprintf(f, "VT %.1f %.1f %.1f %g %g %g %.5f %.5f\n", l.x + v[0] * r, cy + v[1] * r, l.z + v[2] * r, v[0], v[1], v[2], s, t);
    }
    static const int faces[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0}, {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
    std::vector<uint32_t> idx;
    idx.reserve(nidx);
    for (size_t i = 0; i < lights.size(); ++i)
        for (auto& fc : faces)
            for (int k = 0; k < 3; ++k) idx.push_back((uint32_t)(i * 6 + fc[k]));
    size_t i = 0;
    for (; i + 10 <= idx.size(); i += 10)
        std::fprintf(f, "IDX10 %u %u %u %u %u %u %u %u %u %u\n", idx[i], idx[i + 1], idx[i + 2], idx[i + 3], idx[i + 4], idx[i + 5], idx[i + 6],
                     idx[i + 7], idx[i + 8], idx[i + 9]);
    for (; i < idx.size(); ++i) std::fprintf(f, "IDX %u\n", idx[i]);
    // One LOD from 0 (X-Plane ignores LOD ranges that don't start at 0); the plugin picks the band.
    std::fprintf(f, "\nATTR_LOD 0 200000\nANIM_begin\nANIM_hide -1 0.0005 %s\nATTR_light_level 0 1 %s\nTRIS 0 %zu\nANIM_end\n", gain_dataref, gain_dataref, nidx);
    return std::fclose(f) == 0;
}

size_t write_b2_mesh_obj(const std::string& path, const std::vector<ObjLamp>& lamps, const Band& band, double intensity_cd) {
    const uint16_t mask = (uint16_t)((1u << band.thin_shift) - 1);
    std::vector<const ObjLamp*> keep;
    keep.reserve(lamps.size());
    for (const ObjLamp& l : lamps)
        if ((l.street_pos & mask) == 0) keep.push_back(&l);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return 0;
    // X-Plane wants the first LOD to start at 0 m (otherwise it ignores the ranges and draws every band
    // everywhere). A band that starts further out gets a leading 0..near LOD holding one degenerate triangle.
    const bool lead = band.near_m > 0;
    const size_t nvt = keep.size() * 6, nidx = keep.size() * 24, nlead = lead ? 3 : 0;
    std::fprintf(f, "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nTEXTURE_LIT lamp_lit.png\nGLOBAL_luminance %.0f\nGLOBAL_no_shadow\n",
                 band_luminance(intensity_cd, band));
    std::fprintf(f, "POINT_COUNTS %zu 0 0 %zu\n\n", nvt, nidx + nlead);
    const float r = band.radius_m;
    // Octahedron: +x -x +y -y +z -z, normals pointing out.
    static const float d[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const ObjLamp* l : keep) {
        float s, t;
        palette_uv(l->color, l->level, s, t);
        const float cy = l->y + r;  // lift so the lower tip stays at lamp height, never under the ground
        for (auto& v : d)
            std::fprintf(f, "VT %.1f %.1f %.1f %g %g %g %.4f %.4f\n", l->x + v[0] * r, cy + v[1] * r, l->z + v[2] * r, v[0], v[1], v[2], s, t);
    }
    // 8 faces: each combination of (+/-x, +/-y, +/-z), wound consistently.
    static const int faces[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0}, {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
    std::vector<uint32_t> idx;
    idx.reserve(nidx + nlead);
    for (size_t k = 0; k < nlead; ++k) idx.push_back(0);
    for (size_t i = 0; i < keep.size(); ++i)
        for (auto& fc : faces)
            for (int k = 0; k < 3; ++k) idx.push_back((uint32_t)(i * 6 + fc[k]));
    size_t i = 0;
    for (; i + 10 <= idx.size(); i += 10)
        std::fprintf(f, "IDX10 %u %u %u %u %u %u %u %u %u %u\n", idx[i], idx[i + 1], idx[i + 2], idx[i + 3], idx[i + 4], idx[i + 5], idx[i + 6],
                     idx[i + 7], idx[i + 8], idx[i + 9]);
    for (; i < idx.size(); ++i) std::fprintf(f, "IDX %u\n", idx[i]);
    // Hidden by day: the instance passes lumengrid/spike/day (1 = day, 0 = night).
    if (lead) std::fprintf(f, "\nATTR_LOD 0 %.0f\nTRIS 0 3\n", band.near_m);
    std::fprintf(f, "\nATTR_LOD %.0f %.0f\nANIM_begin\nANIM_hide 0.5 1.5 %s\nTRIS %zu %zu\nANIM_end\n", band.near_m, band.far_m, kDayDataref, nlead, nidx);
    std::fclose(f);
    return keep.size();
}

}  // namespace lg::spike
