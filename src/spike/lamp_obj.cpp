// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/lamp_obj.h"

#include "common/png_write.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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

static uint32_t pos_hash(const LodLight& l, uint32_t seed) {
    uint32_t h = (uint32_t)(int32_t)std::lround(l.x * 4) * 0x9E3779B1u ^ ((uint32_t)(int32_t)std::lround(l.z * 4) + seed) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}

int dusk_group(const LodLight& l) { return (int)(pos_hash(l, 0x1234u) % kDuskGroups); }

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

bool write_lights_fx(const std::string& path, const std::vector<LodLevel>& levels, const LightFx& fx, FxCounts* counts) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    FxCounts cnt;
    auto unit = [](uint32_t h) { return (h >> 8) * (1.0f / 16777216.0f); };
    // Which ~3 km district (0.027 deg) a light is in, from the piece's origin: the same in every piece and level.
    const double kx = 111320.0 * std::cos(fx.lat0 * 0.017453292519943295);
    auto district_dark = [&](const LodLight& l) {
        const double lat = fx.lat0 - l.z / 110540.0, lon = fx.lon0 + l.x / kx;
        const int32_t di = (int32_t)std::floor(lat / 0.027), dj = (int32_t)std::floor(lon * std::cos(std::floor(lat) * 0.017453292519943295) / 0.027);
        uint32_t h = (uint32_t)di * 0x9E3779B1u ^ ((uint32_t)dj + 0x7F4A7C15u) * 0x85EBCA77u;
        h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
        return unit(h) < fx.night_off;
    };
    struct Item { LodLight l; float cd; };
    // Block key: dusk group, night mode (0 always, 1 off at night, 2 shown by day/evening only, 3 shown at
    // night only), flicker phase bucket (-1 none).
    std::map<std::tuple<int, int, int>, std::vector<Item>> blocks;
    // X-Plane requires the first LOD to start at 0 and otherwise treats it as starting at 0 (the lights then
    // drew right on top of X-Plane's own lamps up close). A near gap is filled with one invisible, degenerate
    // triangle, so the lights really start at near_m.
    const bool lead = !levels.empty() && levels.front().near_m > 0;
    std::fprintf(f, "I\n800\nOBJ\n\nTEXTURE lamp_alb.png\nPOINT_COUNTS %d 0 0 %d\n", lead ? 3 : 0, lead ? 3 : 0);
    if (lead) std::fprintf(f, "VT 0 0 0 0 1 0 0 0\nVT 0 0 0 0 1 0 0 0\nVT 0 0 0 0 1 0 0 0\nIDX 0\nIDX 0\nIDX 0\n\nATTR_LOD 0 %.0f\nTRIS 0 3\n", levels.front().near_m);
    for (const LodLevel& lv : levels) {
        blocks.clear();
        for (const LodLight& l : lv.lights) {
            int g = fx.dusk_dataref ? dusk_group(l) : 0;
            float drift = 1.0f + ((pos_hash(l, 0xC0105u) & 1023) / 1023.0f - 0.5f) * 0.08f;
            LodLight c = l;
            c.g = std::min(1.0f, l.g * drift);
            c.b = std::min(1.0f, l.b * drift);
            const bool tail = l.cls == kClsTraffic || l.cls == kClsHouse || l.g < 0.2f;  // traffic and house light are not lamps: no flicker, no dimming
            const bool sodium = l.b < 0.3f && !tail, led = !sodium && !tail;
            int flick = -1;
            if (!tail && fx.flicker && fx.flicker_dataref && unit(pos_hash(l, 0xF11Cu)) < (sodium ? 1.0f / 300 : 1.0f / 1000)) {
                flick = (int)(unit(pos_hash(l, 0xF4A5u)) * 14);  // phase in steps of 0.05 over 0..0.7
                ++cnt.flicker;
            }
            int mode = 0;
            if (fx.night_dataref || fx.night_state >= 0) {
                if ((l.cls == kClsTraffic || l.cls == kClsHouse) && unit(pos_hash(l, 0x7A0Fu)) < fx.cls_night_off[l.cls]) mode = 1;
                else if (!tail && l.cls == kClsMotorway && fx.hwy_off > 0 && unit(pos_hash(l, 0x4A0Fu)) < fx.hwy_off) mode = 1;
                else if (!tail && l.cls == kClsStreet && fx.night_off > 0 && l.cd / std::max<uint16_t>(1, l.n) < 13000.0f && district_dark(l) &&
                         (fx.night_half >= 1 || unit(pos_hash(l, 0x0FF5u)) < fx.night_half))
                    mode = 1;  // small-street lamps (by their average) in a district that switches off
                else if (led && unit(pos_hash(l, 0xD1A1u)) < fx.night_dim) mode = 2;
            }
            if (fx.night_state >= 0) {  // one state in the file: no hidden copies, no night animation
                ++cnt.lights;
                if (mode == 1) { ++cnt.night_off; if (fx.night_state == 1) continue; }
                float cd = l.cd;
                if (mode == 2) { ++cnt.dimmed; if (fx.night_state == 1) cd *= fx.dim_factor; }
                blocks[{g, 0, flick}].push_back({c, cd});
                continue;
            }
            blocks[{g, mode, flick}].push_back({c, l.cd});
            ++cnt.lights;
            if (mode == 1) ++cnt.night_off;
            if (mode == 2) {
                blocks[{g, 3, flick}].push_back({c, l.cd * fx.dim_factor});
                ++cnt.dimmed;
            }
        }
        std::fprintf(f, "\nATTR_LOD %.0f %.0f\n", lv.near_m, lv.far_m);
        for (auto& [key, items] : blocks) {
            auto [g, mode, flick] = key;
            int depth = 0;
            if (fx.dusk_dataref) { std::fprintf(f, "ANIM_begin\nANIM_hide -1 %.4f %s\n", (g + 0.5) / kDuskGroups, fx.dusk_dataref); ++depth; }
            if (mode == 1 || mode == 2) { std::fprintf(f, "ANIM_begin\nANIM_hide 0.5 9 %s\n", fx.night_dataref); ++depth; }
            if (mode == 3) { std::fprintf(f, "ANIM_begin\nANIM_hide -9 0.5 %s\n", fx.night_dataref); ++depth; }
            if (flick >= 0) { std::fprintf(f, "ANIM_begin\nANIM_hide %.3f %.3f %s\n", flick * 0.05, flick * 0.05 + 0.3, fx.flicker_dataref); ++depth; }
            for (const Item& it : items) {
                const LodLight& l = it.l;
                if (fx.aim) {
                    // Width: the omni share of a directional billboard. Interpolated by warmth (blue channel) so
                    // merged mixed lights land in between.
                    float hps = std::clamp((0.42f - l.b) / 0.24f, 0.0f, 1.0f);
                    std::fprintf(f, "LIGHT_PARAM spot_params_bb_pm %.1f %.1f %.1f %.3f %.3f %.3f %.0fcd 0 1 0 %.2f\n", l.x, l.y, l.z, l.r, l.g, l.b,
                                 merged_cd({l.x, l.y, l.z, l.r, l.g, l.b, it.cd, 0, 0, l.n}, fx.merge_alpha, fx.cell_m) * fx.cd_scale, 0.25f + 0.45f * hps);
                } else
                    std::fprintf(f, "LIGHT_PARAM spot_params_bb_pm %.1f %.1f %.1f %.3f %.3f %.3f %.0fcd 0 0 0 1\n", l.x, l.y, l.z, l.r, l.g, l.b,
                                 merged_cd({l.x, l.y, l.z, l.r, l.g, l.b, it.cd, 0, 0, l.n}, fx.merge_alpha, fx.cell_m) * fx.cd_scale);
            }
            while (depth--) std::fprintf(f, "ANIM_end\n");
        }
    }
    if (counts) *counts = cnt;
    return std::fclose(f) == 0;
}

// Light classes are kept apart only in cells finer than this (bands out to ~16 km); beyond, the late-night
// difference between classes is invisible, and merging them saves lights.
constexpr float kClsMergeM = 100.0f;
static_assert(sizeof(PackedLight) == 16, "packed light is 16 bytes");
PackedLights pack_lights(const std::vector<LodLight>& in) {
    PackedLights p;
    float ext = 0;
    for (const LodLight& l : in) ext = std::max({ext, std::fabs(l.x), std::fabs(l.z)});
    p.scale = std::max(0.002f, ext / 32000.0f);
    p.v.reserve(in.size());
    auto q16 = [](float v) { return (int16_t)std::clamp((long)std::lround(v), -32767L, 32767L); };
    auto c8 = [](float v) { return (uint8_t)std::clamp((long)std::lround(v * 255.0f), 0L, 255L); };
    for (const LodLight& l : in) {
        PackedLight q{};
        q.x = q16(l.x / p.scale);
        q.y = q16(l.y * 4.0f);
        q.z = q16(l.z / p.scale);
        q.r = c8(l.r); q.g = c8(l.g); q.b = c8(l.b);
        q.flags = (uint8_t)((l.far_only ? 1 : 0) | ((l.cls & 3) << 1));
        q.cd = (uint16_t)std::clamp((long)std::lround(std::log2(std::max(1.0f, l.cd)) * 2048.0f), 0L, 65535L);
        q.n = l.n;
        p.v.push_back(q);
    }
    return p;
}
std::vector<LodLight> unpack_lights(const PackedLights& p) {
    std::vector<LodLight> out;
    out.reserve(p.v.size());
    for (const PackedLight& q : p.v)
        out.push_back({q.x * p.scale, q.y * 0.25f, q.z * p.scale, q.r / 255.0f, q.g / 255.0f, q.b / 255.0f, std::exp2(q.cd / 2048.0f), (uint8_t)(q.flags & 1),
                       (uint8_t)((q.flags >> 1) & 3), q.n});
    return out;
}

static float smooth01(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
float merged_cd(const LodLight& l, float alpha, float cell_m) {
    if (l.n <= 1) return l.cd;
    const float n = (float)l.n;
    const float K = 1.3f * std::pow(std::max(1.0f, cell_m / 88.0f), 2.3f);
    float cd = l.cd * std::min(1.0f, K / n);
    const float ramp = smooth01(88.0f, 500.0f, cell_m) * (1.0f - 0.5f * smooth01(700.0f, 1500.0f, cell_m));
    if (alpha > 0 && ramp > 0) cd *= std::pow(1.0f + ramp * (n - 1.0f), alpha);
    return cd;
}

std::vector<LodLevel> build_lod_levels(const std::vector<SrcLamp>& lamps, const std::vector<LodSpec>& specs) {
    std::vector<LodLevel> out;
    for (const LodSpec& sp : specs) {
        LodLevel lv{sp.near_m, sp.far_m, {}};
        if (sp.cell_m <= 0) {
            lv.lights.reserve(lamps.size());
            for (const SrcLamp& l : lamps) {
                const float* c = l.rgb[0] >= 0 ? l.rgb : lamp_color(l.color);
                lv.lights.push_back({l.x, l.y, l.z, c[0], c[1], c[2], l.cd, l.far_only, l.cls});
            }
        } else {
            struct Acc { double w = 0, x = 0, y = 0, z = 0, r = 0, g = 0, b = 0; uint32_t n = 0; uint8_t cls = 0; };
            std::unordered_map<uint64_t, Acc> cells;
            for (const SrcLamp& l : lamps) {
                int64_t cx = (int64_t)std::floor(l.x / sp.cell_m), cz = (int64_t)std::floor(l.z / sp.cell_m);
                const bool cell_m_keep_cls = sp.cell_m < kClsMergeM;
                Acc& a = cells[(((uint64_t)(cx + (1 << 29)) << 32) | (uint32_t)(cz + (1 << 30))) ^ (cell_m_keep_cls ? (uint64_t)l.cls << 62 : 0)];
                a.cls = cell_m_keep_cls ? l.cls : 0;
                const float* c = l.rgb[0] >= 0 ? l.rgb : lamp_color(l.color);
                a.w += l.cd; a.x += l.x * l.cd; a.y += l.y * l.cd; a.z += l.z * l.cd;
                a.r += c[0] * l.cd; a.g += c[1] * l.cd; a.b += c[2] * l.cd;
                ++a.n;
            }
            lv.lights.reserve(cells.size());
            for (auto& [k, a] : cells) {
                double m = std::max(a.r, std::max(a.g, a.b));
                if (m <= 0) continue;
                lv.lights.push_back({(float)(a.x / a.w), (float)(a.y / a.w), (float)(a.z / a.w), (float)(a.r / m), (float)(a.g / m), (float)(a.b / m), (float)m, 0, a.cls,
                                     (uint16_t)std::min<uint32_t>(a.n, 65535)});
            }
            // deterministic order (unordered_map iteration order is not)
            std::sort(lv.lights.begin(), lv.lights.end(), [](const LodLight& p, const LodLight& q) { return p.x != q.x ? p.x < q.x : p.z != q.z ? p.z < q.z : p.cls < q.cls; });
        }
        out.push_back(std::move(lv));
    }
    return out;
}

template <class CellOf>
static std::vector<LodLight> merge_by(const std::vector<LodLight>& in, float cell_m, CellOf cell_of) {
    struct Acc { double w = 0, x = 0, y = 0, z = 0, r = 0, g = 0, b = 0; uint32_t n = 0; uint8_t cls = 0; };
    std::unordered_map<uint64_t, Acc> cells;
    cells.reserve(in.size() / 2 + 16);
    for (const LodLight& l : in) {
        int64_t cx, cz;
        cell_of(l, cx, cz);
        const bool cell_m_keep_cls = cell_m < kClsMergeM;
        Acc& a = cells[(((uint64_t)(cx + (1 << 29)) << 32) | (uint32_t)(cz + (1 << 30))) ^ (cell_m_keep_cls ? (uint64_t)l.cls << 62 : 0)];
        a.cls = cell_m_keep_cls ? l.cls : 0;
        double w = l.cd;  // same weights as build_lod_levels: a lamp's max-channel intensity
        a.w += w; a.x += l.x * w; a.y += l.y * w; a.z += l.z * w;
        a.r += l.r * w; a.g += l.g * w; a.b += l.b * w;
        a.n += l.n;
    }
    // Light is conserved here (sums and counts); merged_cd decides how bright the merged light is drawn.
    std::vector<LodLight> out;
    out.reserve(cells.size());
    for (auto& [k, a] : cells) {
        double m = std::max(a.r, std::max(a.g, a.b));
        if (m <= 0 || a.w <= 0) continue;
        out.push_back({(float)(a.x / a.w), (float)(a.y / a.w), (float)(a.z / a.w), (float)(a.r / m), (float)(a.g / m), (float)(a.b / m), (float)m, 0, a.cls,
                       (uint16_t)std::min<uint32_t>(a.n, 65535)});
    }
    std::sort(out.begin(), out.end(), [](const LodLight& p, const LodLight& q) { return p.x != q.x ? p.x < q.x : p.z != q.z ? p.z < q.z : p.cls < q.cls; });
    return out;
}

std::vector<LodLight> merge_lights(const std::vector<LodLight>& in, float cell_m) {
    if (cell_m <= 0) return in;
    return merge_by(in, cell_m, [cell_m](const LodLight& l, int64_t& cx, int64_t& cz) {
        cx = (int64_t)std::floor(l.x / cell_m);
        cz = (int64_t)std::floor(l.z / cell_m);
    });
}

std::vector<LodLight> merge_lights_aniso(const std::vector<LodLight>& in, float cell_m, int k, float ang) {
    if (cell_m <= 0) return in;
    if (k <= 1) return merge_lights(in, cell_m);
    const double ca = std::cos(ang), sa = std::sin(ang), along = (double)cell_m * k;
    return merge_by(in, cell_m, [=](const LodLight& l, int64_t& cx, int64_t& cz) {
        const double r = l.x * ca + l.z * sa, t = -l.x * sa + l.z * ca;  // along the view, across it
        cx = (int64_t)std::floor(t / cell_m);
        cz = (int64_t)std::floor(r / along);
    });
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
