// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Tests of what keeps the number of lights on screen down without being seen (docs/07-optimization.md): one light for each
// spot on screen, the night state written into a file, and pieces behind hills.
#include "common/geo.h"
#include "spike/far_look.h"
#include "spike/hills.h"
#include "spike/lamp_obj.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>
#include <tuple>

using namespace lg;
using namespace lg::spike;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static float seen(float cd) { return std::pow(cd, 1 / kSpotPower); }

// Streets every 80 m with a lamp each 35 m, two main roads and a motorway; two strengths if asked for.
static std::vector<LodLight> town(bool two) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> off(-3, 3);
    std::vector<LodLight> v;
    auto put = [&](float x, float z, int road, uint8_t cls, float cd) {
        LodLight l{x + off(rng), 8 + off(rng) * 0.3f, z + off(rng), 1, 0.8f, 0.6f, cd};
        if (rng() % 3 == 0) { l.g = 0.55f; l.b = 0.2f; }
        l.cls = cls; l.road = (uint8_t)road; l.step = (uint8_t)(rng() % 9); l.gap = (uint8_t)(rng() % 60); l.rnd = (uint8_t)(1 + rng() % 255);
        if (two) l.cd_far = cd * 3;
        v.push_back(l);
    };
    for (float a = -2000; a <= 2000; a += 80) for (float b = -2000; b <= 2000; b += 35) { put(a, b, 0, kClsStreet, 4000); put(b, a, 0, kClsStreet, 4000); }
    for (float b = -2000; b <= 2000; b += 30) { put(300, b, 2, kClsStreet, 9000); put(b, -700, 2, kClsStreet, 9000); put(b, 1111, 3, kClsMotorway, 14000); }
    return v;
}
static SpotView eyes(float d, float h, float spot) {
    SpotView v;
    v.spot = spot;
    const float s = 0.03f * d;
    for (const FarView::At& a : {FarView::At{0, h, d}, {s, h, d}, {-s, h, d}, {0, h, d + s}, {0, h, d - s}, {0, h * 1.1f, d}, {0, h * 0.9f, d}}) v.eye[v.n++] = a;
    return v;
}
static float apart(const LodLight& a, const LodLight& b, const SpotView& v) {  // in spots, from the eye that sees them furthest apart
    double most = 0;
    for (int e = 0; e < v.n; ++e) {
        const geo::Vec3 E{v.eye[e].x, v.eye[e].y, v.eye[e].z}, p = geo::Vec3{a.x, a.y, a.z} - E, q = geo::Vec3{b.x, b.y, b.z} - E;
        most = std::max(most, (p * (1 / p.len()) - q * (1 / q.len())).len());
    }
    return (float)(most / v.spot);
}

static void test_spots() {
    for (const bool two : {false, true}) for (const float d : {6000.0f, 20000.0f, 45000.0f}) {
        const std::vector<LodLight> in = town(two);
        const SpotView v = eyes(d, d * 0.12f, 0.0008f);
        std::vector<LodLight> out = in;
        share_spots(out, v);
        std::map<std::tuple<float, float, float>, const LodLight*> at;
        for (const auto& l : in) at[{l.x, l.y, l.z}] = &l;
        double a = 0, b = 0, af = 0, bf = 0;
        for (const auto& l : in) { a += seen(l.cd); af += seen(l.cd_far); }
        size_t strange = 0, big = 0, far_off = 0, mw = 0, mw0 = 0;
        for (const auto& l : out) {
            b += seen(l.cd); bf += seen(l.cd_far);
            const auto it = at.find({l.x, l.y, l.z});
            if (it == at.end()) { ++strange; continue; }  // only places that have a lamp
            if (seen(l.cd) > 1.01f * kSpotMost * seen(it->second->cd)) ++big;
            mw += l.cls == kClsMotorway;
        }
        for (const auto& l : in) mw0 += l.cls == kClsMotorway;
        for (size_t i = 0; i < in.size(); i += 37) {  // wherever there was light there still is
            float best = 1e9f;
            for (const auto& l : out) if (std::fabs(l.x - in[i].x) < 600) best = std::min(best, apart(in[i], l, v));
            if (best > 1.02f) ++far_off;
        }
        std::printf("spots at %2.0f km, %s: %zu -> %zu lights, light %+.2f %%, motorway %zu -> %zu\n", d / 1000, two ? "two strengths" : "one strength", in.size(), out.size(), 100 * (b / a - 1), mw0, mw);
        CHECK(strange == 0); CHECK(big == 0); CHECK(far_off == 0);
        CHECK(std::fabs(b / a - 1) < 0.002);
        if (two) CHECK(std::fabs(bf / af - 1) < 0.002);
        CHECK(out.size() < in.size() * (d < 1e4f ? 0.95 : d < 3e4f ? 0.55 : 0.25));  // the saving itself: this many are not needed
        for (const auto& l : out) if ((l.cd_far > 0) != two) { CHECK(!"strengths kept"); break; }
        // The motorway stays where a side street crosses it: it only gives up lamps to other motorway lamps.
        std::vector<LodLight> only;
        for (const auto& l : in) if (l.cls == kClsMotorway) only.push_back(l);
        share_spots(only, v);
        CHECK(mw >= only.size());
        // The same lamps, whatever order they come in.
        std::vector<LodLight> back(in.rbegin(), in.rend());
        share_spots(back, v);
        CHECK(std::fabs((double)back.size() / out.size() - 1) < 0.03);
    }
    // Up close every lamp is its own light.
    std::vector<LodLight> all = town(false);
    const size_t n = all.size();
    share_spots(all, eyes(4000, 3000, 0.0002f));
    CHECK(all.size() > 0.99 * n);
    std::vector<LodLight> none;
    share_spots(none, eyes(4000, 3000, 0.001f));
    CHECK(none.empty());
}

static void test_night() {
    LightFx fx;
    fx.night_dataref = "x/night"; fx.night_off = 0.4f; fx.night_dim = 0.3f; fx.hwy_off = 0.25f; fx.night_half = 0.8f;
    fx.lat0 = 50.1; fx.lon0 = 8.6;
    const std::vector<LodLight> in = town(true);
    std::vector<LodLight> evening = in, late = in;
    night_lights(evening, fx, false);
    night_lights(late, fx, true);
    CHECK(evening.size() == in.size());
    FxCounts c;
    std::vector<LodLevel> one = {{0, 1e6f, in}};
    const std::string path = "test_lean.obj";
    CHECK(write_lights_fx(path, one, fx, &c));
    std::remove(path.c_str());
    std::printf("late at night: %zu of %zu off, %zu dimmed\n", c.night_off, in.size(), c.dimmed);
    CHECK(c.night_off > 0 && in.size() - late.size() == c.night_off);  // the same lamps go off as with the switch in the file
    double a = 0, b = 0;
    for (const auto& l : in) a += l.cd;
    for (const auto& l : late) b += l.cd;
    CHECK(b < a * 0.95);
}

// Random hills, seen from many places: a piece that counts as hidden must have no point in sight of the camera, over the real ground.
static void test_hills() {
    constexpr int N = HillTile::kN;
    auto ground = [](double la, double lo) {  // metres; rough hills and a flat basin
        const double x = lo * 40, y = la * 55;
        const double h = 420 * std::sin(x) * std::cos(y * 1.3) + 240 * std::sin(x * 2.7 + 1) * std::sin(y * 3.1) + 60 * std::sin(x * 9) * std::cos(y * 11);
        return std::max(0.0, h);
    };
    Skyline::Tiles tiles;
    for (int la = 0; la < 2; ++la) for (int lo = 0; lo < 2; ++lo) {
        auto t = std::make_shared<HillTile>();
        t->low.resize((size_t)N * N);
        for (int i = 0; i < N; ++i) for (int j = 0; j < N; ++j) {
            double low = 1e9;
            for (int a = 0; a <= 4; ++a) for (int b = 0; b <= 4; ++b) low = std::min(low, ground(la + (i + a / 4.0) / N, lo + (j + b / 4.0) / N));
            t->low[(size_t)i * N + j] = (int16_t)std::floor(low);
        }
        tiles[{la, lo}] = std::move(t);
    }
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> u(0, 1);
    size_t hidden = 0, all = 0, wrong = 0, truly = 0;
    for (int c = 0; c < 24; ++c) {
        const double la = 0.7 + 0.6 * u(rng), lo = 0.7 + 0.6 * u(rng), h = ground(la, lo) + (c % 3 ? 5 + 60 * u(rng) : 900 * u(rng));
        Skyline s;
        s.look(tiles, la, lo, h, 120000);
        for (int k = 0; k < 120; ++k) {
            const double size = 0.004 + 0.03 * u(rng), a = 0.05 + 1.85 * u(rng), b = 0.05 + 1.85 * u(rng);
            double top = 0;
            for (int i = 0; i <= 8; ++i) for (int j = 0; j <= 8; ++j) top = std::max(top, ground(a + size * i / 8, b + size * j / 8) + 12);
            const bool hid = s.hides(a, b, a + size, b + size, top, 0);
            ++all;
            bool sight = false;  // any lamp 12 m above the ground in view?
            for (int i = 0; i <= 8 && !sight; ++i) for (int j = 0; j <= 8 && !sight; ++j) {
                const double pa = a + size * i / 8, po = b + size * j / 8, ph = ground(pa, po) + 12;
                const double x = (po - lo) * 111132 * std::cos((pa + la) / 2 * geo::kDeg), y = (pa - la) * 111132, d = std::hypot(x, y);
                bool free = true;
                for (double t = 60; t < d - 60 && free; t += 60) {
                    const double q = t / d;
                    free = ground(la + (pa - la) * q, lo + (po - lo) * q) - t * t / (2 * 6371000.0) < h + (ph - d * d / (2 * 6371000.0) - h) * q;
                }
                sight = free;
            }
            truly += !sight;
            hidden += hid;
            wrong += hid && sight;
        }
    }
    std::printf("hills: %zu of %zu pieces behind the ground, %zu found, %zu wrongly\n", truly, all, hidden, wrong);
    CHECK(wrong == 0);
    CHECK(hidden > truly * 6 / 10);
    // Without ground data, or from high up, nothing is hidden.
    Skyline s;
    CHECK(!s.hides(1, 1, 1.01, 1.01, 0, 0));
    s.look({}, 1, 1, 50, 120000);
    CHECK(!s.hides(1.3, 1.3, 1.31, 1.31, 0, 0));
    s.look(tiles, 1, 1, 9000, 120000);
    CHECK(!s.hides(1.3, 1.3, 1.31, 1.31, ground(1.305, 1.305) + 12, 0));
}

// Lamps a piece leaves out are found with a table for the whole piece (LeftOut); cut into small pieces, where the table is much
// tighter, exactly the same lamps must stay, with the same light.
static void test_left_out() {
    std::mt19937 rng(11);
    auto u = [&](float lo, float hi) { return lo + (hi - lo) * (rng() % 1000003) / 1000003.0f; };
    size_t kept = 0, all = 0, wrong = 0;
    for (int k = 0; k < 60; ++k) {
        const float half = u(400, 9000), d = u(1000, 120000), th = u(0, 6.28f);
        std::vector<LodLight> v;
        for (int i = 0; i < 4000; ++i) {
            LodLight l{u(-half, half), u(-50, 400), u(-half, half), 1, 0.8f, 0.6f, u(1000, 30000)};
            l.cls = (uint8_t)(rng() % 4); l.road = (uint8_t)(rng() % 4); l.step = (uint8_t)(rng() % 40 ? rng() % 10 : 250 + rng() % 6);
            l.gap = (uint8_t)rng(); l.block = (uint8_t)rng(); l.dir = (uint8_t)rng(); l.rnd = (uint8_t)rng();
            v.push_back(l);
        }
        FarView w;
        w.x = d * std::cos(th); w.z = d * std::sin(th); w.y = u(50, 12000);
        w.alpha = u(0.0005f, 0.002f); w.states = (uint8_t)(k % 4); w.round = k % 2 != 0; w.n_also = k % 2 ? 6 : k % 5;
        for (int i = 0; i < w.n_also; ++i) w.also[i] = {(float)w.x + u(-9000, 9000), (float)w.y + u(-500, 9000), (float)w.z + u(-9000, 9000)};
        w.mid = {(float)w.x, (float)w.y, (float)w.z};
        std::vector<LodLight> whole, part, one;
        far_lights(v, w, whole);
        for (size_t i = 0; i < v.size(); i += 8) {
            far_lights(std::vector<LodLight>(v.begin() + i, v.begin() + std::min(v.size(), i + 8)), w, one);
            part.insert(part.end(), one.begin(), one.end());
        }
        all += v.size(); kept += whole.size();
        CHECK(whole.size() == part.size());
        for (size_t i = 0; i < std::min(whole.size(), part.size()); ++i) wrong += whole[i].x != part[i].x || whole[i].cd != part[i].cd || whole[i].cd_far != part[i].cd_far;
    }
    std::printf("left out: %zu of %zu lamps stay, %zu differ between a whole piece and its parts\n", kept, all, wrong);
    CHECK(wrong == 0);
    CHECK(kept > all / 20 && kept < all / 2);
}

int main() {
    test_left_out();
    test_spots();
    test_night();
    test_hills();
    std::printf(g_fail ? "lean: %d FAILED\n" : "lean: all passed\n", g_fail);
    return g_fail != 0;
}
