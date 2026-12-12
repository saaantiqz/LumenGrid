// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// WGS84 geodesy helpers (double precision). Header-only, no X-Plane dependency (unit-tested).
#include <cmath>

namespace lg::geo {

constexpr double kA = 6378137.0;             // WGS84 semi-major axis (m)
constexpr double kF = 1.0 / 298.257223563;   // flattening
constexpr double kE2 = kF * (2.0 - kF);      // first eccentricity squared
constexpr double kDeg = 3.14159265358979323846 / 180.0;

struct Vec3 {
    double x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    double dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    double len() const { return std::sqrt(dot(*this)); }
};

inline Vec3 to_ecef(double lat_deg, double lon_deg, double h) {
    double la = lat_deg * kDeg, lo = lon_deg * kDeg;
    double s = std::sin(la), c = std::cos(la);
    double n = kA / std::sqrt(1.0 - kE2 * s * s);
    return {(n + h) * c * std::cos(lo), (n + h) * c * std::sin(lo), (n * (1.0 - kE2) + h) * s};
}

// Iterative inverse; converges to < 1 mm in 4 iterations for terrestrial heights.
inline void from_ecef(const Vec3& p, double& lat_deg, double& lon_deg, double& h) {
    double lo = std::atan2(p.y, p.x);
    double r = std::sqrt(p.x * p.x + p.y * p.y);
    double la = std::atan2(p.z, r * (1.0 - kE2));
    double hh = 0;
    for (int i = 0; i < 6; ++i) {
        double s = std::sin(la);
        double n = kA / std::sqrt(1.0 - kE2 * s * s);
        hh = r / std::cos(la) - n;
        la = std::atan2(p.z, r * (1.0 - kE2 * n / (n + hh)));
    }
    lat_deg = la / kDeg;
    lon_deg = lo / kDeg;
    h = hh;
}

// Local east/north/up unit vectors at a geodetic position.
inline void enu_axes(double lat_deg, double lon_deg, Vec3& e, Vec3& n, Vec3& u) {
    double la = lat_deg * kDeg, lo = lon_deg * kDeg;
    e = {-std::sin(lo), std::cos(lo), 0};
    n = {-std::sin(la) * std::cos(lo), -std::sin(la) * std::sin(lo), std::cos(la)};
    u = {std::cos(la) * std::cos(lo), std::cos(la) * std::sin(lo), std::sin(la)};
}

// 3x3 affine map (column-major m[col][row]) plus inverse, solved in double.
struct Mat3 {
    double m[3][3] = {};
    Vec3 apply(const Vec3& v) const {
        return {m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z,
                m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z,
                m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z};
    }
    bool inverse(Mat3& out) const {
        const double (&a)[3][3] = m;
        double c00 = a[1][1] * a[2][2] - a[2][1] * a[1][2];
        double c01 = a[2][1] * a[0][2] - a[0][1] * a[2][2];
        double c02 = a[0][1] * a[1][2] - a[1][1] * a[0][2];
        double det = a[0][0] * c00 + a[1][0] * c01 + a[2][0] * c02;
        if (std::fabs(det) < 1e-12) return false;
        double id = 1.0 / det;
        out.m[0][0] = c00 * id;
        out.m[0][1] = c01 * id;
        out.m[0][2] = c02 * id;
        out.m[1][0] = (a[2][0] * a[1][2] - a[1][0] * a[2][2]) * id;
        out.m[1][1] = (a[0][0] * a[2][2] - a[2][0] * a[0][2]) * id;
        out.m[1][2] = (a[1][0] * a[0][2] - a[0][0] * a[1][2]) * id;
        out.m[2][0] = (a[1][0] * a[2][1] - a[2][0] * a[1][1]) * id;
        out.m[2][1] = (a[2][0] * a[0][1] - a[0][0] * a[2][1]) * id;
        out.m[2][2] = (a[0][0] * a[1][1] - a[1][0] * a[0][1]) * id;
        return true;
    }
};

}  // namespace lg::geo
