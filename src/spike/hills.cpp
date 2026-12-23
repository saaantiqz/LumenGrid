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

}  // namespace lg::spike
