// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Plugin logic without X-Plane calls, so host tests can check it: drawn and loading distance, tiles to read,
// and the settings file format.
#include "lamps/placer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lg::spike {

// Lamps are drawn out to the horizon (plus 30 km), at most kMaxVisM (testers: ~200 km is plenty, never more
// than ~350), or to the user's distance. Tiles are read a fixed margin further, and further ahead along the track.
constexpr double kMinRadiusM = 10000.0, kMaxVisM = 300000.0, kMaxRadiusM = 340000.0;
constexpr double kLoadMarginM = 40000.0, kLoadMarginUserM = 15000.0;  // load margin: horizon mode / user distance
constexpr double kAheadS = 90.0, kAheadMaxM = 40000.0;                // read ahead: 90 s of flight, at most 40 km
constexpr double kPreloadNearM = 40000.0;                            // preload: tiles this close only, the rest streams

// Horizontal metres between two lat/lon points (equirectangular at their mean latitude: fine below ~500 km).
inline double ground_dist(double la1, double lo1, double la2, double lo2) {
    double dx = (lo2 - lo1) * 111320.0 * std::cos(0.5 * (la1 + la2) * 0.017453292519943295), dy = (la2 - la1) * 110574.0;
    return std::sqrt(dx * dx + dy * dy);
}

// Metres from (lat0, lon0) to the nearest point of 1x1 degree tile (lat, lon), across the date line too.
inline double tile_near_from(double lat0, double lon0, int lat, int lon) {
    // Nearest point of the tile; longitudes compared across the date line.
    double lo0 = lon0;
    if (lo0 - lon > 180) lo0 -= 360;
    if (lon - lo0 > 179) lo0 += 360;
    double la = std::clamp(lat0, (double)lat, lat + 1.0), lo = std::clamp(lo0, (double)lon, lon + 1.0);
    return ground_dist(lat0, lo0, la, lo);
}

// Drawn and loading distance for a camera height and the user's distance setting (0: to the horizon).
struct Radii { double vis, load; };
inline Radii radii_for(double alt_m, int range_km) {
    const double horizon = std::sqrt(2.0 * 6371000.0 * std::max(alt_m, 50.0));
    Radii r;
    r.vis = std::clamp(horizon + 30000.0, 50000.0, kMaxVisM);
    if (range_km > 0) r.vis = std::clamp(range_km * 1000.0, kMinRadiusM, r.vis);
    r.load = std::min(r.vis + (range_km > 0 ? kLoadMarginUserM : kLoadMarginM), kMaxRadiusM);
    return r;
}

// Tiles (lat, lon) whose nearest point is within `radius_m` of (lat, lon): what the plugin reads at that distance.
std::vector<std::pair<int, int>> tiles_within(double lat, double lon, double radius_m);

// Settings file and presets. Defaults (1.2): a bit softer than 1.1.1 (testers, VR): brightness 80 %, traffic
// and house light 70 %.
constexpr int kRangeMinKm = 20, kRangeMaxKm = 300;  // distance slider; the right end means "to the horizon"
struct Settings {
    lamps::PlaceOptions opt = default_place();
    float bright = 0.8f;  // 0.25-2: intensity, which is also the dot size in X-Plane
    int range_km = 0;     // 0: to the horizon, else 20-300 km
    bool fade = false;
    float color = 0.0f;     // -1 all orange sodium .. 0 regional mix .. +1 all white LED (street lamps only)
    float alt_dim = 0.0f;   // 0-0.7: brightness taken off at high altitude (0 = off)
    bool late_night = true; // part-night switch-off and dimming after 00:30 local, where that is the practice
    int quality = 2;        // 0 Low, 1 Medium, 2 High, 3 Ultra: how far lights that overlap on screen are merged
    float merge_boost = 0.25f;  // 0-0.6: merged far lights written brighter by (lamps merged)^this, so detail levels match
    // Per computer (kept when a preset is loaded or settings are pasted; not written into presets):
    int fps_target = 0;     // FPS guard: 0 off, else 15-120
    std::string off_near;   // airports where LumenGrid stays off: "EGLL KJFK:8" (ICAO[:km])
    static lamps::PlaceOptions default_place() {
        lamps::PlaceOptions o;
        o.traffic = 0.7f;
        o.houses = 0.7f;
        return o;
    }
};

// `machine`: also write the per-computer lines (FPS guard, airports): the prefs file, not presets.
std::string settings_to_text(const Settings& s, const std::string& name, bool machine = false);
// Tolerant reader: unknown or missing lines keep their defaults, values are clamped, broken numbers ignored.
// Returns false when nothing in the text looks like LumenGrid settings.
bool settings_from_text(const std::string& text, Settings& out);

// A preset or pasted settings, keeping this computer's own lines (FPS guard, airports) from `cur`.
inline Settings keep_machine(Settings s, const Settings& cur) {
    s.fps_target = cur.fps_target;
    s.off_near = cur.off_near;
    return s;
}

// ---- 1.2 features -------------------------------------------------------------------------------
// Lamp colour: shift < 0 mixes a street lamp's colour towards orange sodium, > 0 towards white LED (4000 K).
void shift_color(float rgb[3], float shift);

// High-altitude dimming in 4 levels (each change rewrites the light files, so few, with 250 m hysteresis):
// level 0 below 2,000 m, 1 to 4,500 m, 2 to 7,000 m, 3 above. Brightness factor = 1 - amount * level / 3.
int alt_dim_level(double alt_m, int cur);
// The height it goes by: above sea level, but at most twice the height above the ground, so it starts from nothing
// at a high airport (La Paz, 4,060 m: 1.2 dimmed on the ground). Twice, so at cruise mountains passing below do
// not switch the level (and rewrite the light files) back and forth. ground_m unknown (NaN): above sea level.
inline double alt_dim_height(double alt_m, double ground_m) {
    if (!std::isfinite(ground_m)) return alt_m;
    return std::min(alt_m, 2.0 * std::max(0.0, alt_m - ground_m));
}
inline float alt_dim_factor(int level, float amount) { return 1.0f - std::clamp(amount, 0.0f, 0.7f) * level / 3.0f; }

// FPS guard: when the frame rate stays under the target, the drawing distance shrinks step by step (to at
// least kGuardMinKm); when it is well above for a while, it grows back until there is no limit.
// With a frame cap (or vsync) near the target it can never be well above, so holding the target for a while
// also grows it, one step as a try: if the frame rate drops again, it goes back to where it was and waits twice
// as long before the next try (30 s up to 10 min).
constexpr double kGuardMinKm = 40.0;
constexpr double kGuardTryS = 30.0, kGuardTryMaxS = 600.0, kGuardUndoS = 120.0, kGuardCalmS = 900.0;
struct FpsGuard {
    double limit_km = 0;  // 0: no limit
    double low_s = 0, high_s = 0;
    double hold_s = 0, wait_s = kGuardTryS;  // time at or above the target; how much of it the next try needs
    double prev_km = 0, up_s = 0;            // distance before the last step up (0: none to undo), time since it
    double good_s = 0;                       // time since the last step down
    // fps: typical frame rate over the last `dt` seconds; cur_km: distance drawn now. True when the limit changed.
    bool update(int target, double fps, double dt, double cur_km);
};
// The distance setting with the guard's limit applied (0 = horizon, as range_km).
inline int guarded_range_km(int range_km, double limit_km) {
    if (limit_km <= 0) return range_km;
    int lim = (int)std::lround(limit_km);
    return range_km > 0 ? std::min(range_km, lim) : lim;
}

// Airports where LumenGrid stays off ("ICAO" or "ICAO:km", 1-50 km, default kOffNearKm), e.g. airports
// whose scenery already brings its own street lights.
constexpr float kOffNearKm = 5.0f;
struct OffNear { std::string icao; float km; };
std::vector<OffNear> parse_off_near(const std::string& text);
std::string off_near_text(const std::vector<OffNear>& v);  // normalised: "EGLL KJFK:8"

// ---- pieces: what costs an X-Plane call, and which light files stay loaded -----------------------
// Whether showing detail level `band` on a piece that shows `cur` (-1: nothing) uses up one of the frame's
// few X-Plane changes. By day nothing is set up, so it never does: pieces that were already down asked every
// frame, used the changes up, and up to all the other pieces stayed up the whole day.
inline bool costs_change(int band, int cur, bool day_off) { return !day_off && band >= 0 && band != cur; }
// Whether a loaded light file that is not on screen stays loaded: the detail level its piece wants, or one next
// to it, while the piece is in reach. A piece just past the drawn distance wants nothing yet (want < 0) but has
// the level it will come in with prepared (`prep`); that one stays too, or it is loaded and dropped for ever.
// root: a tile's own object stays in any case (cheap, far view).
inline bool keep_band(int band, int want, int prep, bool in_reach, bool root) {
    const int w = want >= 0 ? want : prep;
    if (w < 0) return false;
    return (in_reach && band >= w - 1 && band <= w + 1) || (root && band == want);
}

// ---- quality: lights that overlap on screen are merged (1.2) -------------------------------------
// Seen at a shallow angle, a city is squashed vertically: lamps one behind the other along the line of sight
// land within a pixel or two of each other on screen. Those are merged into one light (summed intensity)
// along the view direction; across the view nothing changes, so the far city keeps its width and density.
// px: largest vertical spread on screen (pixels) merged into one light. hscale: merge cells across the view
// (1 = as 1.1.1). kmax: longest merge strip, in merge cells. Ultra: no merging along the view (1.1.1 look).
struct QualitySpec { float px, hscale; int kmax; };
inline QualitySpec quality_spec(int q) {
    switch (std::clamp(q, 0, 3)) {
        // Merging along the view follows the camera, so lights shift a little when it turns or zooms: only for
        // slower PCs. High (default) and Ultra never do it (1.2 testing: blinking and moving lights).
        case 0: return {2.5f, 1.4f, 16};  // Low
        case 1: return {1.0f, 1.0f, 8};   // Medium: lights that overlap within a pixel
        case 2: return {0.0f, 1.0f, 1};   // High (default): as 1.1.1
        default: return {0.0f, 0.8f, 1};  // Ultra: smaller merge cells, more lights
    }
}
const char* quality_name(int q);
constexpr int kRadialSectors = 64;  // merge strips point at the camera in steps of 360/64 = 5.6 degrees
// How many merge cells long a strip along the view can be: the vertical screen angle `dbeta` (radians) seen
// at ground distance `rho` from a camera `h_rel` metres above the ground there, over the cell size (earth's
// curvature lowers far ground, which makes it steeper). 0 when the camera is at or below the ground.
inline double radial_ratio(double dbeta, double rho, double h_rel, double cell_m) {
    const double h = h_rel + rho * rho / (2.0 * 6371000.0);
    if (h < 20.0 || cell_m <= 0 || dbeta <= 0) return 0.0;
    return dbeta * rho * rho / (h * cell_m);
}
// Strip length in cells (1, 2, 4, 8, 16) for a ratio, with hysteresis around the current one: a change rewrites
// the light file, so it only changes when the ratio has clearly moved past a step.
int radial_k(double ratio, int cur_k, int kmax);
// Direction step (0..kRadialSectors-1) for an angle in radians; `cur` is kept while the angle stays within
// 1.25 half-steps of its centre. sector_angle: the step's centre.
int radial_sector(double ang, int cur);
inline double sector_angle(int s) { return (s + 0.5) * 6.283185307179586 / kRadialSectors; }

// ---- the list of pieces ---------------------------------------------------------------------------
// Grows in blocks and never moves what it holds. A plain vector copies everything when it is full: 10 ms at
// 65,000 pieces, 50 ms at 330,000, in one frame of X-Plane (1.2 flight log: a 26 ms frame).
template <class T>
class BlockList {
public:
    static constexpr size_t kShift = 8, kBlock = size_t(1) << kShift;
    size_t size() const { return n_; }
    bool empty() const { return n_ == 0; }
    T& operator[](size_t i) { return blocks_[i >> kShift][i & (kBlock - 1)]; }
    const T& operator[](size_t i) const { return blocks_[i >> kShift][i & (kBlock - 1)]; }
    T& back() { return (*this)[n_ - 1]; }
    T& emplace_back() {
        if (n_ == blocks_.size() * kBlock) blocks_.push_back(std::make_unique<T[]>(kBlock));
        return (*this)[n_++];
    }
    struct Iter {
        BlockList* l;
        size_t i;
        T& operator*() const { return (*l)[i]; }
        Iter& operator++() { ++i; return *this; }
        bool operator!=(const Iter& o) const { return i != o.i; }
    };
    Iter begin() { return {this, 0}; }
    Iter end() { return {this, n_}; }
private:
    std::vector<std::unique_ptr<T[]>> blocks_;
    size_t n_ = 0;
};
// Empties a piece for its next use. Its number (`gen`) goes up, always: a light file or object that was asked for
// in an earlier use and comes in late is told apart by it. (1.2 set it back to 1 each time, so a late one could
// be taken for the new place's.)
template <class C>
void renew_piece(C& c) {
    const auto gen = c.gen + 1;
    c = C{};
    c.gen = gen;
}

// ---- bug report ---------------------------------------------------------------------------------
// What a bug report takes from Log.txt. Reports are posted in public, so other programs' text stays out, also
// when one of them left its line unfinished and ours follows on it.
//   head: the system and graphics card lines at the top (at most 60, ends where X-Plane starts on plugins).
//   ours: LumenGrid's own messages, from "LumenGrid:" on, and X-Plane's own lines that name LumenGrid.
void bug_report_lines(const std::string& log, std::vector<std::string>& head, std::vector<std::string>& ours);
// Replaces every spelling of a folder (either kind of slash, any letter case) by `to`.
void hide_folder(std::string& text, std::string folder, const std::string& to);
// Replaces anything that looks like an email address by "<email>".
void hide_emails(std::string& text);

}  // namespace lg::spike
