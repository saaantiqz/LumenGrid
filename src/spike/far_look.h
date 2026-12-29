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
    float wide = 1;              // see wide_view
    uint8_t states = 0;          // which of the two strengths of a lamp to give: kGlowNear | kGlowFar, see below; 0: as at this distance
    // Where else the camera may be, same frame: the lamps wanted from there are given too, so an outside view that swings to
    // and fro finds everything there already, instead of lamps that come and go with every move. round: these places alone
    // decide (`mid`: their middle), so the choice does not depend on where the camera is among them.
    static constexpr int kMaxAlso = 7;
    struct At { float x, y, z; } also[kMaxAlso] = {}, mid = {};
    bool round = false;
    int n_also = 0;
    float flat = 0;              // the lamps get this many times the light flat_share leaves them, seen from flat_at; 0: all of it
    At flat_at = {};
};

// Every light stays at its real place, whatever the camera does. (Tried and dropped: far ones drawn a little nearer the camera,
// in front of X-Plane's power lines. X-Plane moves the camera after the plugin has read it, so they slid about with every move,
// and lights stood in front of the buildings that should hide them; docs/07 section 12.)

// How strong lamps far out may be, by how much of the world one pixel shows (radians): 1 for a view 74 degrees wide on 1920 pixels, less
// for a wider one. X-Plane draws every lamp as at least 3 x 3 pixels, so in a view of 110 degrees four times the lamps pile up on the same
// spot: from 25 km on the city burnt out to a white band (user's pictures over Los Angeles, 2026-12-28).
float wide_view(float pixel);
// How much of its light a far lamp may show, seen as flat as this: kFlatLeast .. 1. The flatter, the more lamps fall on the same pixels:
// from 170 m over Los Angeles 24 on each, a white band from 8 to 26 km (user's picture, 2026-12-28). down: sine of the angle one looks
// down at, at the lamp. Outside, the files are for every height of the camera: there lamps are switched off instead (LightFx::thin).
constexpr float kFlatLeast = 0.125f, kFlatMost = 0.1f;  // kFlatMost: from 6 degrees on nothing changes, however wide the view
float flat_share(double d, float down, float wide);

// X-Plane's lamps light the ground under them, and that light ends at a distance (docs/07 section 9). Past it a lamp of
// ours has to be stronger, or a dim line follows the camera across the city. The distance hangs on the camera, which an
// outside view can move by kilometres in a second, much faster than files can be written: so a piece near the line holds
// each lamp in both strengths, only one of them shown, and the plugin switches them lamp by lamp as the camera moves
// (LodLight::cd and cd_far, LightFx::glow_dataref).
double ground_light_mid(double hfov_deg);        // where half of the ground light is gone; a wide view ends it closer
float glow_share(double d, double ground_mid);   // share of the lamps at distance d in their far strength, 0..1
// Light of a side-street lamp as one sees it, as a multiple of the lamp alone. down: sine of the angle one looks down at.
float glow_near(double d, float down);           // where X-Plane lights the ground
float glow_far(double d, float down, double ground_mid);  // past it
void glow_range(const FarView& v, float x, float z, float* near_t, float* far_t);  // the two as far_lights writes them at x, z
enum : uint8_t { kGlowNear = 1, kGlowFar = 2 };
uint8_t glow_states(double nearest, double farthest, double ground_mid);  // what a piece between these distances should hold
bool glow_outdated(uint8_t states, double nearest, double farthest, double ground_mid);  // it is about to miss one it needs

void far_lights(const std::vector<LodLight>& in, const FarView& v, std::vector<LodLight>& out);
// The same look for the pieces closer than about 4 km, whose files do not depend on the camera. closest: the ones around X-Plane's own
// lamps. False: this lamp is not drawn.
bool near_light(LodLight& l, bool closest);

// ---- one light for each spot on screen (docs/07-optimization.md) ----
// Lamps that fall on the same spot of the screen, seen from every one of these places, need only one light: a lamp that close
// to a more important one gives its light to it. The lamps that stay keep their real place; there is no grid.
struct SpotView {
    static constexpr int kMaxEyes = 9;
    FarView::At eye[kMaxEyes] = {};  // camera places, in the lights' frame
    int n = 0;
    float spot = 0;                  // radians
};
constexpr float kSpotMost = 6.0f;    // no lamp carries more than this many times its own light, so none becomes a big dot
// Lights that fall on one pixel add up as candela ^ (1 / this): between cd_for's power and the 0.55 of weak lamps (compared for
// powers from 0.55 to 0.85, docs/07-optimization.md).
constexpr float kSpotPower = 1.4f;
void share_spots(std::vector<LodLight>& lights, const SpotView& v);
// Makes up for chance in a piece with few lamps, some of them much stronger than others: with `on` eighths of them on
// (LightFx::off_dataref) they give that part of the light, not up to a third more or less.
void even_out(std::vector<LodLight>& lights, int on);
// The same for lamps that go off by the corner of their piece (LightFx::thin): `share` as in glow_dataref now, the camera at `eye`.
// Together those that are on give what flat_share leaves of all. By chance alone two files for one view were up to 1.6 x apart.
void even_corners(std::vector<LodLight>& lights, const float box[4], const float share[4], int fine, const FarView::At& eye, float wide);

// How far the lamps of a piece written for one view are from those another one wants, both with all their places (0: not at
// all; 1: twice as many on some street). The piece's origin stands for all of it.
struct ViewChange {
    float more;   // it lacks lamps: seen at once
    float less;   // it has more than it takes: only costs a little, no hurry
    float light;  // a piece that holds only its far strength: how much too bright or dim it is by now (1: 2 x)
};
ViewChange view_change(const FarView& written, const FarView& now);
// With two round views `more` and `less` hang on the rounds alone, and this is all of `light`.
float light_change(const FarView& written, const FarView& now);
constexpr float kViewMore = 0.40f, kViewLess = 1.0f, kViewLight = 0.35f;  // written again from here on

// A piece's lamps as kept in RAM: its own, or (bigger pieces) those of the small pieces it covers, so most lamps are
// there only once. lat, lon, h: the origin of its frame.
struct PieceSrc {
    double lat = 0, lon = 0, h = 0;
    PackedLights own;
    std::vector<std::shared_ptr<const PieceSrc>> parts;  // with lamps of their own
    // Its own lamps again, in 2 bytes each instead of 12, when smaller pieces have the very same ones (fold): lamp k is the next one, of
    // those that KeepRule(from_m) keeps, in from[picks[k] / 27]; the rest of the number is what rounding did to its place in both.
    struct Folded {
        std::vector<uint16_t> picks;
        std::vector<std::shared_ptr<const PieceSrc>> from;
        double from_m = 0;
    };
    std::unique_ptr<const Folded> folded;
    size_t size() const { return folded ? folded->picks.size() : own.size(); }
    size_t bytes() const { return own.bytes() + parts.size() * sizeof(parts[0]) + (folded ? sizeof(Folded) + folded->picks.size() * 2 + folded->from.size() * sizeof(parts[0]) : 0); }
};
std::vector<LodLight> own_lights(const PieceSrc& p);    // without those of its parts
std::vector<LodLight> piece_lights(const PieceSrc& p);
// Keeps p's own lamps as picks from `from` (`which`: for each lamp, the number of the piece it is in), if every one of them comes back
// bit for bit; else p stays as it is.
bool fold(PieceSrc& p, std::vector<std::shared_ptr<const PieceSrc>> from, const std::vector<uint16_t>& which, double from_m);

// What a piece that is never shown closer than d metres has to keep in RAM: the lamps any camera up to 14 km
// high could still want there.
struct KeepRule {
    KeepRule(double d, float alpha, float rows);
    template <class Lamp> bool keep(const Lamp& l) const { return l.step >= 254 || (l.gap == 255 ? min_gap_[l.step & 15][l.road & 3] < 1e8f : gap_[l.gap] >= min_gap_[l.step & 15][l.road & 3]); }
private:
    float min_gap_[16][4];
    float gap_[256];
};

}  // namespace lg::spike
