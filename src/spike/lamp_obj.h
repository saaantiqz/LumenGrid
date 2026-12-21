// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Writes lamp chunks as X-Plane OBJ8 files for the path-B spike.
//  B1: one LIGHT_PARAM spot_params_bb_pm (photometric, candela) per lamp.
//  B2: one tiny emissive octahedron per lamp, physically scaled with GLOBAL_luminance (cd/m^2),
//      split into distance bands; each band's size is ~1.2 px at its far edge and its
//      luminance is set so every lamp keeps the same luminous intensity (energy conserved).
// No X-Plane dependency: unit-tested on the host.
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace lg::spike {

struct ObjLamp {
    float x, y, z;       // metres in the chunk's OBJ frame (x east, y up, z south)
    uint8_t color;       // 0 = HPS ~2050 K, 1 = LED 3000 K, 2 = LED 4000 K
    uint8_t level;       // 0..3 brightness variant (0.85, 0.95, 1.05, 1.15)
    uint16_t street_pos; // index along its street (thinning keeps multiples of 2^k)
};

constexpr int kColors = 3, kLevels = 4;
extern const float kColorLin[kColors][3];  // normalised linear RGB (max channel 1)
extern const float kLevel[kLevels];
// Lamp colour index for the light objects: 0..2 as kColorLin, 3 = cool LED 5000-5700 K (first-generation
// retrofits and much of Asia and the Middle East). The B2/carpet palettes keep only the first three.
constexpr int kLampColors = 4;
const float* lamp_color(int c);

// Per-instance dataref that hides the B2 meshes by day (value 1).
constexpr const char* kDayDataref = "lumengrid/spike/day";

struct Band { float near_m, far_m, radius_m; int thin_shift; };
std::vector<Band> default_bands();

// Relative luminance Y of a linear RGB colour.
float luminance_y(const float rgb[3]);
// Mean projected area of a regular octahedron with vertex distance r: sqrt(3) * r^2.
inline double octa_mean_area(double r) { return 1.7320508075688772 * r * r; }
// GLOBAL_luminance (cd/m^2) for one band so that a level-1.0 lamp has intensity_cd.
double band_luminance(double intensity_cd, const Band& b);

// Texture pair shared by all B2 meshes: palette cells (colour x level), 16x16 px.
bool write_palette_textures(const std::string& dir);  // lamp_alb.png, lamp_lit.png
void palette_uv(int color, int level, float& s, float& t);

bool write_b1_lights_obj(const std::string& path, const std::vector<ObjLamp>& lamps, double intensity_cd, float max_dist_m = 100000);
// Merged-light LOD object: one LIGHT_PARAM spot_params_bb_pm per light, grouped in ATTR_LOD ranges.
// cls: 0 street/flood lamp, 1 traffic, 2 house light. Classes are never merged together, so late-night
// effects can treat them differently (traffic thins out, houses go dark, lamps follow the council policy).
struct LodLight { float x, y, z, r, g, b, cd; uint8_t far_only = 0, cls = 0; uint16_t n = 1; };  // n: lamps merged into it
struct LodLevel { float near_m, far_m; std::vector<LodLight> lights; };
// A piece's lights as kept in RAM (1.1.2: 16 bytes a light instead of 32, so the lamp data in RAM halves):
// positions in steps of `scale` metres (y in quarter metres), colour in 8 bits a channel, intensity on a log
// scale (0.03 % steps), unpacked only while a light file is written.
struct PackedLight { int16_t x, y, z; uint8_t r, g, b, flags; uint16_t cd, n, spare; };
struct PackedLights {
    float scale = 1;
    std::vector<PackedLight> v;
    size_t size() const { return v.size(); }
};
PackedLights pack_lights(const std::vector<LodLight>& in);
std::vector<LodLight> unpack_lights(const PackedLights& p);
// named_light: nullptr = photometric LIGHT_PARAM spot_params_bb_pm per light; otherwise LIGHT_NAMED <name> x y z
// (fixed colour/intensity from X-Plane's lights.txt, used to compare per-light cost).
bool write_lod_lights_obj(const std::string& path, const std::vector<LodLevel>& levels, const char* named_light = nullptr);
// Realistic variant: each light gets a switch-on group (0..kDuskGroups-1, from a hash of its position, so
// single lamps switch one by one and merged far lights switch by block) and a slight colour drift (aging,
// binning: +-4 %). Group k is wrapped in ANIM_hide while `dusk_dataref` <= (k + 0.5) / kDuskGroups.
constexpr int kDuskGroups = 4;
int dusk_group(const LodLight& l);
bool write_lod_lights_obj_dusk(const std::string& path, const std::vector<LodLevel>& levels, const char* dusk_dataref);

// Night effects, all driven by per-instance datarefs (null = effect off):
//  - aim: lights face up (what an aircraft sees is the lit road and the lamp from above). LED full-cutoff
//    heads fade towards the horizon (billboard width 0.25), sodium drop-lens heads stay more omni (0.7).
//  - late-night switch-off: `night_off` of small-street lights (< 20,000 cd, i.e. single residential lamps)
//    hide while night_dataref > 0.5.
//  - late-night dimming: `night_dim` of LED lights are written twice, full and at dim_factor, and swap on night_dataref.
//  - flicker: with `flicker` set, ~1/300 of sodium and ~1/1000 of LED lights hide for 30 % of a cycle
//    (flicker_dataref runs 0..1), each with its own phase, like failing lamps cycling.
struct LightFx {
    const char* dusk_dataref = nullptr;
    const char* night_dataref = nullptr;
    const char* flicker_dataref = nullptr;
    float night_off = 0, night_dim = 0, dim_factor = 0.5f;
    float cls_night_off[4] = {0, 0, 0, 0};  // share of traffic / house lights gone late at night (everywhere)
    bool flicker = false;
    bool aim = true;
    float cd_scale = 1.0f;  // user "Light size": X-Plane sizes a billboard by its intensity, so smaller = dimmer
    // Late-night state written into the file instead of hidden copies (1.1.2): -1 = both states in the file,
    // switched by night_dataref (LED lamps stored twice); 0 = evening (every lamp, full); 1 = late night
    // (part-night lamps and the late share of traffic/houses left out, dimmed lamps written dimmed).
    int night_state = -1;
    // Merged lights written brighter by n^merge_alpha (1.1.2): X-Plane draws one light of 4x the intensity
    // dimmer than 4 lights, so a merged level looked darker than the one nearer it (a line across cities).
    float merge_alpha = 0.0f;
    float cell_m = 0;  // merge cell size the lights were made with (0 = single lamps): see merged_cd
    // Late night by district (1.1.2): the piece's origin (degrees) places each light in a ~3 km district;
    // night_off is the share of districts going dark, night_half the share of lamps that go in such a district,
    // hwy_off the share of motorway lamps (class 3) switched off.
    double lat0 = 0, lon0 = 0;
    float night_half = 1.0f, hwy_off = 0.0f;
};
// Light classes (LodLight::cls): 0 street lamp, 1 traffic, 2 house light, 3 motorway lamp.
constexpr uint8_t kClsStreet = 0, kClsTraffic = 1, kClsHouse = 2, kClsMotorway = 3;
// Intensity a merged light (n lamps, summed intensity l.cd) is drawn with, in cells of cell_m metres:
//  - a few lamps merged close up must not look like one big lamp hanging in the air: at most K times their
//    average, K = 1.3 up to 88 m cells (out to ~25 km), then growing a little faster than the cell area, so the
//    light per area climbs smoothly with distance (1.1.2 had full sums from 200 m cells: a step at 25 km);
//  - far merged lights get the boost n^alpha (X-Plane draws one bright light smaller than the many it
//    replaces), phased in from 88 m to 500 m cells and halved again towards the 1.5 km cells at the horizon,
//    so the horizon is a softer glow instead of big white dots.
float merged_cd(const LodLight& l, float alpha, float cell_m);
struct FxCounts { size_t lights = 0, night_off = 0, dimmed = 0, flicker = 0; };
bool write_lights_fx(const std::string& path, const std::vector<LodLevel>& levels, const LightFx& fx, FxCounts* counts = nullptr);

// Sub-pixel merging: lamps falling in the same horizontal cell of `cell_m` metres become one light at
// their intensity-weighted centroid, with the summed intensity and weighted colour (light is conserved).
// cell_m <= 0 keeps every lamp.
struct LodSpec { float near_m, far_m, cell_m; };
// rgb: a colour of its own (linear, max channel 1) instead of the palette's, when rgb[0] >= 0.
struct SrcLamp { float x, y, z; uint8_t color, level; float cd; uint8_t far_only = 0, cls = 0; float rgb[3] = {-1, 0, 0}; };
std::vector<LodLevel> build_lod_levels(const std::vector<SrcLamp>& lamps, const std::vector<LodSpec>& specs);
// The same merge applied to already-merged lights (merging is associative: per-channel intensities add,
// positions are intensity-weighted). cell_m <= 0 returns the input.
std::vector<LodLight> merge_lights(const std::vector<LodLight>& in, float cell_m);
// Merge along the view: cells `cell_m` wide across and k * cell_m long along the direction `ang` (radians, in
// the x-z plane, pointing at the camera), fixed in the world. k <= 1 is merge_lights.
std::vector<LodLight> merge_lights_aniso(const std::vector<LodLight>& in, float cell_m, int k, float ang);

// ---- Far carpet (hybrid v2) ----------------------------------------------------------------------
// One small emissive octahedron per merged light, for distances where X-Plane's own lights cost too
// much CPU. Its photometric intensity is encoded in a shared texture (16 colour steps from sodium to
// 4000 K x 32 brightness steps of 2^(1/4)), so one GLOBAL_luminance serves every dot of a band.
// Brightness is scaled at run time by a per-instance value (ATTR_light_level on `gain_dataref`,
// 0..1, where kCarpetPhysicalGain = physically matched); value ~0 hides the carpet (daytime).
constexpr int kCarpetHues = 16, kCarpetLevels = 32;
constexpr double kCarpetMinCd = 10000.0;                         // level 0
constexpr double kCarpetRefCd = kCarpetMinCd * 215.2694823;      // level 31 = 2^(31/4) x level 0
constexpr double kCarpetHeadroom = 16.0;                         // gain 1.0 = 16x physical (X-Plane's own lights read brighter than physical)
constexpr float kCarpetPhysicalGain = (float)(1.0 / kCarpetHeadroom);
bool write_carpet_texture(const std::string& dir);  // carpet_lit.png (albedo: lamp_alb.png)
// Texture cell for a light: hue from its (max-normalised) colour, level from its intensity.
// `extra_scale` returns the factor > 1 to apply to the dot's area when cd exceeds the top level.
void carpet_cell(const LodLight& l, int& hue, int& level, double& extra_scale);
double carpet_luminance(float radius_m);  // GLOBAL_luminance for the band's dot radius
bool write_carpet_obj(const std::string& path, const std::vector<LodLight>& lights, float radius_m, const char* gain_dataref);

// Returns number of lamps written (after thinning).
size_t write_b2_mesh_obj(const std::string& path, const std::vector<ObjLamp>& lamps, const Band& band, double intensity_cd);

}  // namespace lg::spike
