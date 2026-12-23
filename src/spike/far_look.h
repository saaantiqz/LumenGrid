// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Which lamps are drawn from far away, and how (docs/07). No X-Plane dependency: the plugin, the tests and the
// picture tool (tests/view_tool.cpp) all use this one rule.
//
// Every light is a real lamp in its real place; nothing is merged. From the camera, lamps closer together than
// `alpha` radians on screen run into one line anyway, so of those only every 2nd, 4th, 8th... along the street is
// drawn. Streets that would lie closer together than `rows` x alpha are left out whole, the least important first:
// side streets, then main roads, then motorways. So a far city stays a net of thin lines with dark gaps, never
// random dots. How close things look depends on where the camera is (distance, height, direction of the street),
// not on where it looks: turning the head changes nothing. A lamp on its way out gets dimmer first, so nothing
// switches on or off.
#include "lamps/placer.h"
#include "spike/lamp_obj.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace lg::spike {

struct XpLight { float rgb[3] = {1, 1, 1}; float cd = 0; };  // a street light of X-Plane's lights.txt (cd 0: not there)
constexpr float kXpDefaultBright = 0.8f;                     // the brightness setting X-Plane's own lamps match

// A placed lamp as a light: colour and intensity of X-Plane's own lamp where it copies one, ours otherwise.
// x, y, z: its place in the piece's frame. table: lamps::kNumXpLights entries.
LodLight lamp_light(const lamps::RoadLamp& l, float x, float y, float z, const XpLight* table);

struct FarView {
    double x = 0, y = 0, z = 0;  // camera in the lights' frame (x east, y up, z south), metres
    float alpha = 0.001f;        // quality setting, see quality_spec
    float rows = 2.5f;
    float power = 0.5f;          // drawn lamps stand for the ones left out: intensity x (lamps stood for)^power
    float unhaze = 0.6f;         // share of the haze's reddening taken back, so white lamps stay white far out
    float ground_mid = 13600;    // see ground_light_mid
    uint8_t states = 0;          // which of the two strengths of a lamp to give: kGlowNear | kGlowFar, see below; 0: as at this distance
    // Where else the camera may be, same frame: the lamps wanted from there are given too, so an outside view that swings to
    // and fro finds everything there already, instead of lamps that come and go with every move. round: these places alone
    // decide (`mid`: their middle), so the choice does not depend on where the camera is among them.
    static constexpr int kMaxAlso = 7;
    struct At { float x, y, z; } also[kMaxAlso] = {}, mid = {};
    bool round = false;
    int n_also = 0;
};

// Every light stays at its real place, whatever the camera does. (Tried and dropped: far ones drawn a little nearer the camera,
// in front of X-Plane's power lines. X-Plane moves the camera after the plugin has read it, so they slid about with every move,
// and lights stood in front of the buildings that should hide them; docs/07 section 12.)

// X-Plane's lamps light the ground under them, and that light ends at a distance (docs/07 section 9). Past it a lamp of
// ours has to be stronger, or a dim line follows the camera across the city. The distance hangs on the camera, which an
// outside view can move by kilometres in a second, much faster than files can be written: so a piece near the line holds
// each lamp in both strengths, only one of them shown, and the plugin switches them lamp by lamp as the camera moves
// (LodLight::cd and cd_far, LightFx::glow_dataref).
double ground_light_mid(double hfov_deg);        // where half of the ground light is gone; a wide view ends it closer
float glow_share(double d, double ground_mid);   // share of the lamps at distance d in their far strength, 0..1
// Light of a side-street lamp as one sees it, as a multiple of the lamp alone. down: sine of the angle one looks down at.
float glow_near(double d, float down);           // where X-Plane lights the ground
float glow_far(double d, float down);            // past it
void glow_range(const FarView& v, float x, float z, float* near_t, float* far_t);  // the two as far_lights writes them at x, z
enum : uint8_t { kGlowNear = 1, kGlowFar = 2 };
uint8_t glow_states(double nearest, double farthest, double ground_mid);  // what a piece between these distances should hold
bool glow_outdated(uint8_t states, double nearest, double farthest, double ground_mid);  // it is about to miss one it needs

void far_lights(const std::vector<LodLight>& in, const FarView& v, std::vector<LodLight>& out);

// ---- one light for each spot on screen (docs/07-optimization.md) ----
// Lamps that fall on the same spot of the screen, seen from every one of these places, need only one light: a lamp that close
// to a more important one gives its light to it. The lamps that stay keep their real place; there is no grid.
struct SpotView {
    static constexpr int kMaxEyes = 9;
    FarView::At eye[kMaxEyes] = {};  // camera places, in the lights' frame
    int n = 0;
    float spot = 0;                  // radians
};
constexpr float kSpotPx = 0.8f;      // spot size in pixels (at 1.0 the streets look a little coarser at 4 x zoom)
constexpr float kSpotMost = 6.0f;    // no lamp carries more than this many times its own light, so none becomes a big dot
// Lights that fall on one pixel add up as candela ^ (1 / this): between cd_for's power and the 0.55 of weak lamps (compared for
// powers from 0.55 to 0.85, docs/07-optimization.md).
constexpr float kSpotPower = 1.4f;
void share_spots(std::vector<LodLight>& lights, const SpotView& v);

// How far the lamps of a piece written for one view are from those another one wants, both with all their places (0: not at
// all; 1: twice as many on some street). The piece's origin stands for all of it.
struct ViewChange {
    float more;   // it lacks lamps: seen at once
    float less;   // it has more than it takes: only costs a little, no hurry
    float light;  // a piece that holds only its far strength: how much too bright or dim it is by now (1: 2 x)
};
ViewChange view_change(const FarView& written, const FarView& now);
constexpr float kViewMore = 0.40f, kViewLess = 1.0f, kViewLight = 0.35f;  // written again from here on

// A piece's lamps as kept in RAM: its own, or (bigger pieces) those of the small pieces it covers, so most lamps are
// there only once. lat, lon, h: the origin of its frame.
struct PieceSrc {
    double lat = 0, lon = 0, h = 0;
    PackedLights own;
    std::vector<std::shared_ptr<const PieceSrc>> parts;  // with lamps of their own
    size_t bytes() const { return own.size() * sizeof(PackedLight) + parts.size() * sizeof(parts[0]); }
};
std::vector<LodLight> piece_lights(const PieceSrc& p);

// What a piece that is never shown closer than d metres has to keep in RAM: the lamps any camera up to 14 km
// high could still want there.
struct KeepRule {
    KeepRule(double d, float alpha, float rows);
    bool keep(const LodLight& l) const { return l.step >= 254 || (l.gap == 255 ? min_gap_[l.step & 15][l.road & 3] < 1e8f : gap_[l.gap] >= min_gap_[l.step & 15][l.road & 3]); }
private:
    float min_gap_[16][4];
    float gap_[256];
};

}  // namespace lg::spike
