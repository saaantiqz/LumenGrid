// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Unit tests for src/common/geo.h (no framework; exits non-zero on failure).
#include "common/geo.h"

#include <cstdio>
#include <cstdlib>

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } \
    } while (0)

using namespace lg::geo;

int main() {
    // Round trip at several latitudes/heights, < 1 mm.
    const double pts[][3] = {{33.9425, -118.4081, 38.0}, {0, 0, 0}, {51.47, -0.4543, 25}, {-33.94, 151.18, 6}, {64.1, -21.9, 2000}, {33.9, -118.4, 11000}};
    for (auto& p : pts) {
        Vec3 e = to_ecef(p[0], p[1], p[2]);
        double la, lo, h;
        from_ecef(e, la, lo, h);
        Vec3 e2 = to_ecef(la, lo, h);
        CHECK((e - e2).len() < 1e-3);
        CHECK(std::fabs(h - p[2]) < 1e-3);
    }
    // Equator/prime meridian: x = a.
    Vec3 o = to_ecef(0, 0, 0);
    CHECK(std::fabs(o.x - kA) < 1e-6 && std::fabs(o.y) < 1e-6 && std::fabs(o.z) < 1e-6);
    // ENU axes are orthonormal and "up" moves height.
    Vec3 e, n, u;
    enu_axes(33.94, -118.40, e, n, u);
    CHECK(std::fabs(e.dot(n)) < 1e-12 && std::fabs(e.dot(u)) < 1e-12 && std::fabs(n.dot(u)) < 1e-12);
    {
        Vec3 base = to_ecef(33.94, -118.40, 0);
        double la, lo, h;
        from_ecef(base + u * 100.0, la, lo, h);
        CHECK(std::fabs(h - 100.0) < 1e-3);
    }
    // 1 degree of latitude near 34N is ~110.9 km.
    double d = (to_ecef(34.5, -118, 0) - to_ecef(33.5, -118, 0)).len();
    CHECK(d > 110800 && d < 111000);
    // Matrix inverse.
    Mat3 m;
    m.m[0][0] = 2; m.m[1][1] = 3; m.m[2][2] = 4; m.m[1][0] = 1; m.m[2][1] = -1;
    Mat3 inv;
    CHECK(m.inverse(inv));
    Vec3 v{1.5, -2, 7};
    Vec3 r = inv.apply(m.apply(v));
    CHECK((r - v).len() < 1e-12);

    std::printf(g_fail ? "geo: %d failures\n" : "geo: all passed\n", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
