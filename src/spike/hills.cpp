// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "spike/hills.h"

#include "common/geo.h"

#include <algorithm>
#include <cmath>

namespace lg::spike {

namespace {
constexpr double kM = 111132.0, kEarthR = 6371000.0, kTurn = 2 * 3.14159265358979323846;
constexpr double kFirstM = 300.0;  // closer ground hides nothing: a cockpit is not a point, and squares are coarse
}

std::shared_ptr<const HillTile> hill_tile(const std::vector<float>& v, const std::vector<uint32_t>& tri) {
    constexpr int N = HillTile::kN;
    if (tri.empty()) return nullptr;
    std::vector<float> low((size_t)N * N, 1e9f);
    std::vector<uint8_t> unknown((size_t)N * N, 0);
    for (size_t t = 0; t + 2 < tri.size(); t += 3) {
        const float* p[3] = {&v[(size_t)tri[t] * 3], &v[(size_t)tri[t + 1] * 3], &v[(size_t)tri[t + 2] * 3]};
        float x[3], y[3], h[3];
        for (int k = 0; k < 3; ++k) { x[k] = p[k][0] * N; y[k] = p[k][1] * N; h[k] = p[k][2]; }
        const float hmin = std::min({h[0], h[1], h[2]});
        const int x0 = std::max(0, (int)std::floor(std::min({x[0], x[1], x[2]}))), x1 = std::min(N - 1, (int)std::floor(std::max({x[0], x[1], x[2]})));
        const int y0 = std::max(0, (int)std::floor(std::min({y[0], y[1], y[2]}))), y1 = std::min(N - 1, (int)std::floor(std::max({y[0], y[1], y[2]})));
        if (std::isnan(h[0] + h[1] + h[2])) {  // some meshes leave heights to a raster, which is not read: it may be lower here
            for (int i = y0; i <= y1; ++i) for (int j = x0; j <= x1; ++j) unknown[(size_t)i * N + j] = 1;
            continue;
        }
        // Height over the plane, h = hmin at least; a triangle seen from the side has no plane of use.
        const float det = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        const bool small = (x1 - x0) * (y1 - y0) == 0 || std::fabs(det) < 1e-6f;
        const float a = small ? 0 : ((h[1] - h[0]) * (y[2] - y[0]) - (h[2] - h[0]) * (y[1] - y[0])) / det;
        const float b = small ? 0 : ((h[2] - h[0]) * (x[1] - x[0]) - (h[1] - h[0]) * (x[2] - x[0])) / det;
        for (int i = y0; i <= y1; ++i) for (int j = x0; j <= x1; ++j) {
            float g = hmin;
            if (!small) {
                // Not over this square at all?
                bool out = false;
                for (int k = 0; k < 3 && !out; ++k) {
                    const int n = (k + 1) % 3;
                    const float ex = (x[n] - x[k]) * (det > 0 ? 1 : -1), ey = (y[n] - y[k]) * (det > 0 ? 1 : -1);  // inside is to the left
                    const float cx = ey > 0 ? (float)j : j + 1.0f, cy = ex > 0 ? i + 1.0f : (float)i;             // the corner furthest to the left
                    out = ex * (cy - y[k]) - ey * (cx - x[k]) < 0;
                }
                if (out) continue;
                g = std::max(hmin, h[0] + a * ((a > 0 ? j : j + 1) - x[0]) + b * ((b > 0 ? i : i + 1) - y[0]));  // the plane's lowest corner
            }
            float& l = low[(size_t)i * N + j];
            l = std::min(l, g);
        }
    }
    auto out = std::make_shared<HillTile>();
    out->low.resize((size_t)N * N);
    for (size_t i = 0; i < low.size(); ++i) out->low[i] = unknown[i] || low[i] > 1e8f || low[i] < -2000 ? kNoGround : (int16_t)std::floor(low[i]);
    return out;
}

// Flat map around the eye; look() and hides() use the same one, so what it bends does not matter.
void Skyline::place(double lat, double lon, double& x, double& y) const {
    double dl = lon - lon_;
    dl -= 360 * std::round(dl / 360);
    x = dl * kM * std::cos((lat + lat_) * 0.5 * geo::kDeg);
    y = (lat - lat_) * kM;
}

void Skyline::look(const Tiles& tiles, double lat, double lon, double h, double far_m) {
    lat_ = lat; lon_ = lon; h_ = h;
    r_.clear();
    for (double r = kFirstM; r < far_m; r += std::max(200.0, 0.006 * r)) r_.push_back((float)r);
    const size_t n = r_.size();
    rise_.assign(n * kDirs, -1e9f);
    constexpr int N = HillTile::kN;
    for (int d = 0; d < kDirs; ++d) {
        const double a = (d + 0.5) * kTurn / kDirs, sx = std::sin(a), sy = std::cos(a);
        float best = -1e9f;
        float* out = &rise_[n * d];
        int tla = 1000, tlo = 1000;
        const int16_t* low = nullptr;
        for (size_t i = 0; i < n; ++i) {
            const double r = r_[i], la = lat + r * sy / kM;
            double lo = lon + r * sx / (kM * std::cos((la + lat) * 0.5 * geo::kDeg));
            if (lo >= 180) lo -= 360; else if (lo < -180) lo += 360;
            const int ila = (int)std::floor(la), ilo = (int)std::floor(lo);
            if (ila != tla || ilo != tlo) {
                tla = ila; tlo = ilo;
                const auto it = tiles.find({ila, ilo});
                low = it != tiles.end() && it->second && it->second->low.size() == (size_t)N * N ? it->second->low.data() : nullptr;
            }
            out[i] = best;  // what lies before this distance
            if (!low) continue;
            const int16_t g = low[std::min(N - 1, (int)((la - ila) * N)) * N + std::min(N - 1, (int)((lo - ilo) * N))];
            if (g != kNoGround) best = std::max(best, (float)((g - h) / r - r / (2 * kEarthR)));
        }
    }
}

bool Skyline::hides(double south, double west, double north, double east, double top, double spare) const {
    const size_t n = r_.size();
    if (!n) return false;
    double x[4], y[4];
    for (int i = 0; i < 4; ++i) place(i & 2 ? north : south, i & 1 ? east : west, x[i], y[i]);
    const double cx = (x[0] + x[1] + x[2] + x[3]) / 4, cy = (y[0] + y[1] + y[2] + y[3]) / 4, mid = std::atan2(cx, cy);
    double from = 0, to = 0, far2 = 0, half = 0;
    for (int i = 0; i < 4; ++i) {
        double a = std::atan2(x[i], y[i]) - mid;
        a -= kTurn * std::round(a / kTurn);
        from = std::min(from, a); to = std::max(to, a);
        far2 = std::max(far2, x[i] * x[i] + y[i] * y[i]);
        half = std::max(half, std::hypot(x[i] - cx, y[i] - cy));
    }
    const double near_m = std::hypot(cx, cy) - half, far_m = std::sqrt(far2);
    if (near_m < 2 * kFirstM || far_m > r_.back()) return false;
    const size_t i0 = (size_t)std::max<ptrdiff_t>(0, std::upper_bound(r_.begin(), r_.end(), (float)near_m) - r_.begin() - 1);
    const size_t i1 = (size_t)(std::lower_bound(r_.begin(), r_.end(), (float)far_m) - r_.begin());
    const double up = top + spare - h_;
    for (int d = (int)std::floor((mid + from) / kTurn * kDirs) - 1, e = (int)std::ceil((mid + to) / kTurn * kDirs) + 1; d < e; ++d) {
        const float* rise = &rise_[n * (size_t)(((d % kDirs) + kDirs) % kDirs)];
        for (size_t i = i0; i <= i1; ++i) {
            const double r = r_[i];
            if (rise[i] <= up / r - r / (2 * kEarthR)) return false;
        }
    }
    return true;
}

HillCut::Frame HillCut::frame(double lat, double lon, double h) {
    geo::Vec3 e, n, u;
    geo::enu_axes(lat, lon, e, n, u);
    const geo::Vec3 o = geo::to_ecef(lat, lon, h);
    double la, lo, x;
    Frame f{lat, lon, h, 0, 0};
    geo::from_ecef(o + n * 1000.0, la, x, x);
    geo::from_ecef(o + e * 1000.0, x, lo, x);
    f.dlat = (la - lat) / 1000;
    f.dlon = (lo - lon) / 1000;
    return f;
}

void HillCut::look(const Skyline::Tiles& tiles, double lat, double lon, double h, double far_m) {
    const Frame f = frame(lat, lon, h);
    const double way[5][2] = {{0, 0}, {kBeside, 0}, {-kBeside, 0}, {0, kBeside}, {0, -kBeside}};
    for (int k = 0; k < 5; ++k) sky_[k].look(tiles, lat + way[k][1] * f.dlat, lon + way[k][0] * f.dlon, h + above + 3, far_m);
}

bool HillCut::hides(const Frame& f, float x, float y, float z) const {
    const double la = f.lat - z * f.dlat, lo = f.lon + x * f.dlon, top = f.h + y + ((double)x * x + (double)z * z) / (2 * kEarthR);
    for (const Skyline& s : sky_) if (!s.hides(la, lo, la, lo, top, kSpare)) return false;
    return true;
}

}  // namespace lg::spike
