// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Heading/pitch/roll for XPLMInstance placement, from a rotation matrix.
// Convention (classic X-Plane object drawing): R = Ry(-heading) * Rx(pitch) * Rz(-roll),
// applied to OBJ coordinates (x east, y up, z south) to get local OpenGL coordinates.
#include "common/geo.h"

#include <cmath>

namespace lg::orient {

struct HPR { double heading_deg = 0, pitch_deg = 0, roll_deg = 0; };

// Element access with m[col][row] layout: at(R, row, col)
inline double at(const geo::Mat3& R, int row, int col) { return R.m[col][row]; }

inline geo::Mat3 compose(const HPR& a) {
    double h = -a.heading_deg * geo::kDeg, p = a.pitch_deg * geo::kDeg, r = -a.roll_deg * geo::kDeg;
    double ch = std::cos(h), sh = std::sin(h), cp = std::cos(p), sp = std::sin(p), cr = std::cos(r), sr = std::sin(r);
    // Ry(h) * Rx(p) * Rz(r)
    double M[3][3] = {  // [row][col]
        {ch * cr + sh * sp * sr, -ch * sr + sh * sp * cr, sh * cp},
        {cp * sr, cp * cr, -sp},
        {-sh * cr + ch * sp * sr, sh * sr + ch * sp * cr, ch * cp}};
    geo::Mat3 R;
    for (int r0 = 0; r0 < 3; ++r0)
        for (int c = 0; c < 3; ++c) R.m[c][r0] = M[r0][c];
    return R;
}

// Gram-Schmidt on columns (keeps column 1 = "up" exact first, then x, then z = x cross y).
inline geo::Mat3 orthonormalize(const geo::Mat3& A) {
    geo::Vec3 y{A.m[1][0], A.m[1][1], A.m[1][2]};
    geo::Vec3 x{A.m[0][0], A.m[0][1], A.m[0][2]};
    y = y * (1.0 / y.len());
    x = x - y * x.dot(y);
    x = x * (1.0 / x.len());
    geo::Vec3 z{x.y * y.z - x.z * y.y, x.z * y.x - x.x * y.z, x.x * y.y - x.y * y.x};
    geo::Mat3 R;
    R.m[0][0] = x.x; R.m[0][1] = x.y; R.m[0][2] = x.z;
    R.m[1][0] = y.x; R.m[1][1] = y.y; R.m[1][2] = y.z;
    R.m[2][0] = z.x; R.m[2][1] = z.y; R.m[2][2] = z.z;
    return R;
}

inline HPR decompose(const geo::Mat3& Rin) {
    geo::Mat3 R = orthonormalize(Rin);
    double p = std::asin(std::fmax(-1.0, std::fmin(1.0, -at(R, 1, 2))));
    double h = std::atan2(at(R, 0, 2), at(R, 2, 2));
    double r = std::atan2(at(R, 1, 0), at(R, 1, 1));
    return {-h / geo::kDeg, p / geo::kDeg, -r / geo::kDeg};
}

}  // namespace lg::orient
