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
};
void far_lights(const std::vector<LodLight>& in, const FarView& v, std::vector<LodLight>& out);

// How much the picture of a piece written for view `a` differs from view `b` (0: not at all; 1: twice as many or
// half as many lamps on some street). The piece's origin stands for all of it.
float view_change(const FarView& a, const FarView& b);
constexpr float kViewChange = 0.40f;  // written again from here on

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
