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
// One light of a light file (LIGHT_PARAM spot_params_bb_pm). cls: 0 street/flood lamp, 1 traffic, 2 house light,
// 3 motorway lamp: late-night effects treat them differently (traffic thins out, houses go dark, lamps follow the
// council's policy).
struct LodLight {
    float x, y, z, r, g, b, cd;
    uint8_t far_only = 0, cls = 0;
    uint8_t road = 0, dir = 0, step = 255, gap = 255, block = 255;  // its street (lamps::RoadLamp); defaults: never left out
    uint8_t pal = 255;  // the region's own colour for this lamp (lamp_color), blended in with distance; 255: none
    uint8_t rnd = 0;    // the lamp's random number (switch-on order, night switch-off); 0 with step 255: none, its place counts
    float cd_far = 0;   // its other strength, past X-Plane's light on the ground (far_look.h); 0: it has only cd
};
struct LodLevel { float near_m, far_m; std::vector<LodLight> lights; };
// A piece's lights as kept in RAM, 12 bytes each: positions in steps of `scale` metres (y in quarter metres), and which of
// the piece's few kinds of light it is (colour in 8 bits a channel, intensity on a log scale of 4 % steps, class). Unpacked
// only while a light file is written.
struct PackedLight { int16_t x, y, z; uint8_t kind, rnd, dir, step, gap, block; };
struct PackedKind { uint8_t r, g, b, flags, cd; };
struct PackedLights {
    float scale = 1;
    std::vector<PackedLight> v;
    std::vector<PackedKind> kinds;
    std::vector<uint8_t> more;  // more than 256 kinds: the upper half of each light's number
    size_t size() const { return v.size(); }
    size_t bytes() const { return v.size() * sizeof(PackedLight) + kinds.size() * sizeof(PackedKind) + more.size(); }
};
PackedLights pack_lights(const std::vector<LodLight>& in);
std::vector<LodLight> unpack_lights(const PackedLights& p);
void unpack_kinds(const PackedLights& p, std::vector<LodLight>& out);  // one light of each kind, no place yet
// named_light: nullptr = photometric LIGHT_PARAM spot_params_bb_pm per light; otherwise LIGHT_NAMED <name> x y z
// (fixed colour/intensity from X-Plane's lights.txt, used to compare per-light cost).
bool write_lod_lights_obj(const std::string& path, const std::vector<LodLevel>& levels, const char* named_light = nullptr);
// Realistic variant: each light gets a switch-on group (0..kDuskGroups-1, from a hash of its position, so
// lamps switch one by one) and a slight colour drift (aging,
// binning: +-4 %). Group k is wrapped in ANIM_hide while `dusk_dataref` <= (k + 0.5) / kDuskGroups.
constexpr int kDuskGroups = 4;
// Dissolve: a value of kLeaving + s/kDuskGroups hides the groups below s and shows the rest, just the opposite of the
// value s/kDuskGroups. A new file coming in and the one it replaces so show each lamp once between them, at every step.
constexpr float kLeaving = 2.0f;
int dusk_group(const LodLight& l);
// Two strengths (LodLight::cd_far): the far one shows where the piece's glow value is above this, else the near one.
float glow_on(const LodLight& l);
// In which order lamps go off where fewer are wanted (LightFx::thin, off_dataref): 0 first .. 15.
int off_turn(const LodLight& l);
// How many turns can be off by the corners of a piece: steps about as large as each other to the eye. Its corner then has -(turns / 16).
// By LightFx::fine: 0 takes the fewest blocks in the file, 1 half as many again, 2 (every turn by itself) twice as many.
constexpr int kOffSteps[] = {0, 4, 8, 10, 12, 13, 14}, kOffStepsFine[] = {0, 2, 4, 6, 8, 9, 10, 11, 12, 13, 14};
float part_on(int turns);  // the part of the lamps still on then (the groups are not quite equal: a lamp has only 256 random numbers)
template <class F> void off_steps(int fine, F f) {
    if (fine == 2) for (int t = 0; t <= 14; ++t) f(t);
    else if (fine == 1) for (const int t : kOffStepsFine) f(t);
    else for (const int t : kOffSteps) f(t);
}
bool off_at(int turn, float value, int fine);  // is a lamp off at this value of its corner?
bool write_lod_lights_obj_dusk(const std::string& path, const std::vector<LodLevel>& levels, const char* dusk_dataref);

// Night effects, all driven by per-instance datarefs (null = effect off):
//  - aim: lights face up (what an aircraft sees is the lit road and the lamp from above). LED full-cutoff
//    heads fade towards the horizon (billboard width 0.25), sodium drop-lens heads stay more omni (0.7).
//  - late-night switch-off: `night_off` of the lamps on side streets hide while night_dataref > 0.5.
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
    // Late-night state written into the file instead of hidden copies (1.2): -1 = both states in the file,
    // switched by night_dataref (LED lamps stored twice); 0 = evening (every lamp, full); 1 = late night
    // (part-night lamps and the late share of traffic/houses left out, dimmed lamps written dimmed).
    int night_state = -1;
    // Late night by district (1.2): the piece's origin (degrees) places each light in a ~3 km district;
    // night_off is the share of districts going dark, night_half the share of lamps that go in such a district,
    // hwy_off the share of motorway lamps (class 3) switched off.
    double lat0 = 0, lon0 = 0;
    float night_half = 1.0f, hwy_off = 0.0f;
    // Lamps with two strengths: four values per piece, 0..1, one for each corner of its box (west, east, west, east; north
    // first), say how far the change has come there. Each lamp follows one corner, the nearer the likelier, so from piece
    // to piece and across each of them the change is smooth.
    const char* glow_dataref[4] = {};
    // Below 0 the same values switch lamps off, those of one strength too: see kOffSteps (and far_look.h, flat_share).
    bool thin = false;
    uint8_t fine = 0;
    const char* off_dataref = nullptr;  // one value for the whole piece, 0..1: that part of its lamps is off, in eighths
    float box[4] = {-1, 1, -1, 1};  // west, east (x), north, south (z)
    const float* reach = nullptr;   // x, y, z of one more light, too weak to see: X-Plane then takes the object to begin there
};
// Light classes (LodLight::cls): 0 street lamp, 1 traffic, 2 house light, 3 motorway lamp.
constexpr uint8_t kClsStreet = 0, kClsTraffic = 1, kClsHouse = 2, kClsMotorway = 3;
struct FxCounts { size_t lights = 0, night_off = 0, dimmed = 0, flicker = 0; };
bool write_lights_fx(const std::string& path, const std::vector<LodLevel>& levels, const LightFx& fx, FxCounts* counts = nullptr);
// The lights as they are in the evening (late = false) or late at night: lamps that are off by then left out, dimmed ones
// dimmed. For a file that is only shown in one of the two, written without the night part of `fx`.
void night_lights(std::vector<LodLight>& lights, const LightFx& fx, bool late);
// Which corner's glow value a lamp with two strengths follows: 0..3, as LightFx::glow_dataref.
int glow_corner(const LodLight& l, const float box[4]);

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
