// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Compares the pictures of two builds, from what look_tool saved for the same camera.
//   look_cmp <X-Plane folder> <ground cache folder> <old.lights> <new.lights> [--size WxH] [--fov DEG] [--power P] [--out PREFIX] [--box x,y,w,h,zoom]
// Lights behind hills are left out (X-Plane's own ground mesh). How bright a light looks: docs/07 sections 3 and 9; that lights in one
// pixel add up, and the brightness curve after it, were checked against three real screenshots (docs/07-optimization.md).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "common/geo.h"
#include "look_sim.h"
#include "common/png_write.h"
#include "scenery/dsf.h"
#include "scenery/scenery.h"

using namespace lg;
namespace {
struct Record { float x, y, z, cd; uint8_t r, g, b, pad; };
struct Dump { double h[9]; std::vector<Record> l; };
bool read(const char* path, Dump& d) {
    std::ifstream f(path, std::ios::binary);
    if (!f.read((char*)d.h, sizeof d.h)) return false;
    f.seekg(0, std::ios::end);
    d.l.resize(((size_t)f.tellg() - sizeof d.h) / sizeof(Record));
    f.seekg(sizeof d.h);
    f.read((char*)d.l.data(), (std::streamsize)(d.l.size() * sizeof(Record)));
    return true;
}
template <class F> void parallel(size_t n, F f) {
    const int T = 6;
    std::vector<std::thread> t;
    for (int k = 0; k < T; ++k) t.emplace_back([&, k] { f(n * k / T, n * (k + 1) / T, k); });
    for (auto& x : t) x.join();
}

// ---- the ground, one height every 1/1200 degree, from X-Plane's triangles
constexpr int kN = 1200;
struct Ground {
    std::map<std::pair<int, int>, std::vector<float>> tiles;
    std::string cache, root;
    std::vector<std::string> packs;
    const std::vector<float>& tile(int la, int lo) {
        auto it = tiles.find({la, lo});
        if (it != tiles.end()) return it->second;
        std::vector<float>& t = tiles[{la, lo}];
        char name[64];
        std::snprintf(name, sizeof name, "/%+03d%+04d.ground", la, lo);
        std::ifstream f(cache + name, std::ios::binary);
        if (f) { t.resize(kN * kN); f.read((char*)t.data(), kN * kN * 4); return t; }
        if (packs.empty()) packs = scen::scenery_pack_order(root);
        const std::string base = scen::base_mesh_path(la, lo, packs);
        if (!base.empty()) {
            scen::ElevGrid el;
            scen::WaterMask water;
            scen::GroundMesh mesh;
            std::string err;
            scen::read_dsf_terrain_file(base, la, lo, 16, el, 64, 1000, water, err, &mesh);  // the mesh comes with the water mask
            std::vector<scen::LL> at(kN * kN);
            for (int i = 0; i < kN * kN; ++i) at[i] = {lo + (i % kN + 0.5) / kN, la + (i / kN + 0.5) / kN};
            mesh.heights(la, lo, at, t);
            for (float& h : t) if (!(h == h)) h = -500;
        }
        if (t.empty()) t.assign(kN * kN, -500.0f);
        const std::string part = cache + name + std::to_string((size_t)std::chrono::steady_clock::now().time_since_epoch().count());  // several may run at the same time
        { std::ofstream o(part, std::ios::binary); o.write((const char*)t.data(), kN * kN * 4); }
        std::error_code ec;
        std::filesystem::rename(part, cache + name, ec);
        return t;
    }
};
struct Raster {  // the tiles around the camera in one array
    int la0, lo0, nla, nlo;
    std::vector<const float*> t;
    float at(double la, double lo) const {
        const double y = (la - la0) * kN - 0.5, x = (lo - lo0) * kN - 0.5;
        const int i = (int)std::floor(y), j = (int)std::floor(x);
        const float a = (float)(y - i), b = (float)(x - j);
        return (px(i, j) * (1 - b) + px(i, j + 1) * b) * (1 - a) + (px(i + 1, j) * (1 - b) + px(i + 1, j + 1) * b) * a;
    }
    float px(int i, int j) const {
        if (i < 0 || j < 0 || i >= nla * kN || j >= nlo * kN) return -500;
        return t[(size_t)(i / kN) * nlo + j / kN][(size_t)(i % kN) * kN + j % kN];
    }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) { std::printf("usage: see the top of tests/look_cmp.cpp\n"); return 2; }
    int W = 1920, H = 1080, box[5] = {0, 0, 0, 0, 0};
    double fov = 0, power = 0.55, below = 0;
    std::string out;
    for (int i = 5; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--size") std::sscanf(argv[i + 1], "%dx%d", &W, &H);
        else if (a == "--fov") fov = std::atof(argv[i + 1]);
        else if (a == "--power") power = std::atof(argv[i + 1]);
        else if (a == "--out") out = argv[i + 1];
        else if (a == "--below") below = std::atof(argv[i + 1]);
        else if (a == "--box") std::sscanf(argv[i + 1], "%d,%d,%d,%d,%d", &box[0], &box[1], &box[2], &box[3], &box[4]);
    }
    Dump d[2];
    if (!read(argv[3], d[0]) || !read(argv[4], d[1])) { std::printf("cannot read the lights\n"); return 2; }
    sim::Camera cam;
    cam.x = d[0].h[0]; cam.y = d[0].h[1]; cam.z = d[0].h[2]; cam.hdg = d[0].h[3]; cam.pitch = d[0].h[4]; cam.roll = d[0].h[5]; cam.fov = fov > 0 ? fov : d[0].h[6]; cam.W = W; cam.H = H;
    cam.set();
    const double lat0 = d[0].h[7], lon0 = d[0].h[8];
    geo::Vec3 e0, n0, u0;
    geo::enu_axes(lat0, lon0, e0, n0, u0);
    const geo::Vec3 O = geo::to_ecef(lat0, lon0, 0);
    auto world = [&](double x, double y, double z, double& la, double& lo, double& h) { geo::from_ecef(O + e0 * x + n0 * y + u0 * z, la, lo, h); };
    double cla, clo, ch;
    world(cam.x, cam.y, cam.z, cla, clo, ch);

    // ---- which lights are behind the ground
    Ground g;
    g.cache = argv[2]; g.root = std::string(argv[1]) + "/";
    std::filesystem::create_directories(g.cache);
    Raster r{(int)std::floor(cla) - 3, (int)std::floor(clo) - 4, 7, 9, {}};
    for (int i = 0; i < r.nla; ++i) for (int j = 0; j < r.nlo; ++j) {
        const double dla = std::max({0.0, r.la0 + i - cla, cla - r.la0 - i - 1}), dlo = std::max({0.0, r.lo0 + j - clo, clo - r.lo0 - j - 1}) * std::cos(cla * geo::kDeg);
        static const std::vector<float> sea(kN * kN, -500.0f);
        r.t.push_back(std::hypot(dla, dlo) * 111 < 260 ? g.tile(r.la0 + i, r.lo0 + j).data() : sea.data());
    }
    const auto& under = g.tile((int)std::floor(cla), (int)std::floor(clo));
    if (std::none_of(under.begin(), under.end(), [](float h) { return h > -400; })) { std::printf("no ground found under the camera: is the X-Plane folder right?\n"); return 2; }
    std::vector<uint8_t> seen[2];
    size_t on[2] = {}, hidden[2] = {};
    for (int s = 0; s < 2; ++s) {
        seen[s].assign(d[s].l.size(), 0);
        size_t tot[2][6] = {};
        parallel(d[s].l.size(), [&](size_t a, size_t b, int k) {
            for (size_t i = a; i < b; ++i) {
                const Record& l = d[s].l[i];
                double sx, sy, dist;
                if (!cam.project(l.x, l.y, l.z, sx, sy, dist) || sx < 0 || sy < 0 || sx >= W || sy >= H) continue;
                ++tot[0][k];
                double la, lo, h;
                world(l.x, l.y, l.z, la, lo, h);
                const double step = std::max(60.0, dist / 1200);
                bool hid = false;
                for (double t = step; t < dist - 150 && !hid; t += step) {
                    const double q = t / dist, x = cam.x + (l.x - cam.x) * q, y = cam.y + (l.y - cam.y) * q, z = cam.z + (l.z - cam.z) * q;
                    const double top = 3200 + (x * x + y * y) / 1.2e7;  // no ground above this here: skip the search
                    if (z > top) continue;
                    double pa, po, ph;
                    world(x, y, z, pa, po, ph);
                    hid = r.at(pa, po) > ph + below;
                }
                if (hid) ++tot[1][k]; else seen[s][i] = 1;
            }
        });
        for (int k = 0; k < 6; ++k) { on[s] += tot[0][k]; hidden[s] += tot[1][k]; }
    }

    if (const char* path = std::getenv("LG_SEEN")) {  // the old build's lights in sight: x, y, distance, candela, colour
        std::ofstream f(path, std::ios::binary);
        for (size_t i = 0; i < d[0].l.size(); ++i) {
            if (!seen[0][i]) continue;
            const Record& l = d[0].l[i];
            double sx, sy, dist;
            cam.project(l.x, l.y, l.z, sx, sy, dist);
            const float v[7] = {(float)sx, (float)sy, (float)dist, l.cd, l.r / 255.0f, l.g / 255.0f, l.b / 255.0f};
            f.write((const char*)v, sizeof v);
        }
    }

    // ---- the pictures
    const double zoom = cam.k / 2016.0, S2 = 2 * 0.52 * 0.52, K = 0.78 / (3.14159265 * S2) * std::pow(zoom, 0.85);
    auto paint = [&](int s, double dx, std::vector<float>& im) {
        im.assign((size_t)W * H * 3, 0);
        for (size_t i = 0; i < d[s].l.size(); ++i) {
            if (!seen[s][i]) continue;
            const Record& l = d[s].l[i];
            double sx, sy, dist;
            cam.project(l.x, l.y, l.z, sx, sy, dist);
            sx += dx; sy += dx * 0.6;
            const double q = dist / 100000;
            // 0.55 of docs/07; with another power the same light for a usual far lamp (cd / d^2 = 1.2e-5)
            const double v = l.cd / (dist * dist);
            double A = K * std::pow(1.2e-5 / 2.2e-4, 0.55 - power) * std::pow(v / 2.2e-4, power) * std::exp(-q * q);
            if (l.cd > 11000) A *= std::pow(l.cd / 11000, 0.14 * (power < 0.6));
            const float c[3] = {(float)(A * l.r / 255), (float)(A * l.g / 255 * std::exp(-q / 2.7)), (float)(A * l.b / 255 * std::exp(-q / 1.05))};
            for (int y = std::max(0, (int)sy - 2); y <= std::min(H - 1, (int)sy + 2); ++y)
                for (int x = std::max(0, (int)sx - 2); x <= std::min(W - 1, (int)sx + 2); ++x) {
                    const double gx = x + 0.5 - sx, gy = y + 0.5 - sy;
                    const float w = (float)std::exp(-(gx * gx + gy * gy) / S2);
                    for (int k = 0; k < 3; ++k) im[((size_t)y * W + x) * 3 + k] += c[k] * w;
                }
        }
    };
    auto screen = [](float v) { return 255.0f * std::pow(std::min(1.0f, 0.58f * std::pow(v, 0.8f) + 0.004f), 1 / 2.2f); };  // the curve of the screenshots
    std::vector<float> im[4];
    std::thread t0([&] { paint(0, 0, im[0]); }), t1([&] { paint(1, 0, im[1]); }), t2([&] { paint(1, 0.25, im[3]); });
    paint(0, 0.25, im[2]);  // both pictures with the camera turned by a quarter of a pixel
    t0.join(); t1.join(); t2.join();
    std::vector<float> lum[4], scr[4];
    for (int s = 0; s < 4; ++s) {
        lum[s].resize((size_t)W * H); scr[s].resize((size_t)W * H);
        for (size_t i = 0; i < lum[s].size(); ++i) { lum[s][i] = 0.2126f * im[s][i * 3] + 0.7152f * im[s][i * 3 + 1] + 0.0722f * im[s][i * 3 + 2]; scr[s][i] = screen(lum[s][i]); }
    }
    // Blocks of 16 x 16 pixels: light, and how strong the pattern in them is.
    struct Block { double m[2], c[2], hue[2]; };
    std::vector<Block> bl;
    for (int y = 0; y + 16 <= H; y += 16) for (int x = 0; x + 16 <= W; x += 16) {
        Block b{};
        for (int s = 0; s < 2; ++s) {
            double a = 0, q = 0, re = 0, bu = 0;
            for (int j = 0; j < 16; ++j) for (int i = 0; i < 16; ++i) { const size_t p = (size_t)(y + j) * W + x + i; a += scr[s][p]; q += scr[s][p] * scr[s][p]; re += im[s][p * 3]; bu += im[s][p * 3 + 2]; }
            b.m[s] = a / 256; b.c[s] = std::sqrt(std::max(0.0, q / 256 - b.m[s] * b.m[s])); b.hue[s] = std::log2((re + 1e-3) / (bu + 1e-3));
        }
        if (b.m[0] > 28 || b.m[1] > 28) bl.push_back(b);  // 21: no light at all
    }
    auto pct = [&](auto f, double p) { std::vector<double> v; for (const Block& b : bl) v.push_back(f(b)); if (v.empty()) return 0.0; std::sort(v.begin(), v.end()); return v[(size_t)(p * (v.size() - 1))]; };
    double sum[2] = {}, con[2] = {};
    for (const Block& b : bl) for (int s = 0; s < 2; ++s) { sum[s] += b.m[s]; con[s] += b.c[s]; }
    // Pixels after the slight blur of an eye (3 x 3), against what a quarter of a pixel of camera movement changes.
    auto diff = [&](int a, int b) {
        double e = 0; size_t n = 0;
        for (int y = 1; y < H - 1; ++y) for (int x = 1; x < W - 1; ++x) {
            float v = 0, l = 0;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) { const size_t p = (size_t)(y + j) * W + x + i; const float w = (2 - std::abs(i)) * (2 - std::abs(j)) / 16.0f; v += w * (scr[a][p] - scr[b][p]); l += w * scr[a][p]; }
            if (l > 28) { e += v * v; ++n; }
        }
        return std::sqrt(e / std::max<size_t>(1, n));
    };
    const double e_new = diff(0, 1), e_move = diff(0, 2), e_shimmer = diff(1, 3);
    // Lights that stood alone and have nothing in their place any more.
    size_t alone = 0, lost = 0;
    for (size_t i = 0; i < d[0].l.size(); ++i) {
        if (!seen[0][i]) continue;
        const Record& l = d[0].l[i];
        double sx, sy, dist;
        cam.project(l.x, l.y, l.z, sx, sy, dist);
        const int x = (int)sx, y = (int)sy;
        if (x < 2 || y < 2 || x >= W - 2 || y >= H - 2 || scr[0][(size_t)y * W + x] < 45) continue;
        ++alone;
        float best = 0;
        for (int j = -1; j <= 1; ++j) for (int k = -1; k <= 1; ++k) best = std::max(best, scr[1][(size_t)(y + j) * W + x + k]);
        lost += best - 21 < 0.5f * (scr[0][(size_t)y * W + x] - 21);
    }
    std::printf("%dx%d fov %.0f p %.2f | on screen %7zu -> %7zu (%+.0f %%), in sight %7zu -> %7zu | light %+.1f %%, blocks p5/p50/p95 %+.1f/%+.1f/%+.1f levels, worst %.1f | pattern %+.1f %% | colour p95 %.2f | pixels %.2f levels (camera moved 1/4 px: %.2f, new %.2f) | lost %.2f %%\n",
                W, H, cam.fov, power, on[0], on[1], 100.0 * on[1] / std::max<size_t>(1, on[0]) - 100, on[0] - hidden[0], on[1] - hidden[1], 100 * sum[1] / sum[0] - 100,
                pct([](const Block& b) { return b.m[1] - b.m[0]; }, 0.05), pct([](const Block& b) { return b.m[1] - b.m[0]; }, 0.5), pct([](const Block& b) { return b.m[1] - b.m[0]; }, 0.95),
                pct([](const Block& b) { return std::fabs(b.m[1] - b.m[0]); }, 1.0), 100 * con[1] / con[0] - 100, pct([](const Block& b) { return std::fabs(b.hue[1] - b.hue[0]); }, 0.95), e_new, e_move, e_shimmer, 100.0 * lost / std::max<size_t>(1, alone));
    if (!out.empty()) {
        auto save = [&](const std::string& name, int s, int x0, int y0, int w, int h, int z) {
            std::vector<uint8_t> px((size_t)w * z * h * z * 4);
            for (int y = 0; y < h * z; ++y) for (int x = 0; x < w * z; ++x) {
                const size_t p = (size_t)(y0 + y / z) * W + x0 + x / z;
                for (int c = 0; c < 3; ++c) px[((size_t)y * w * z + x) * 4 + c] = (uint8_t)std::lround(screen(im[s][p * 3 + c]));
                px[((size_t)y * w * z + x) * 4 + 3] = 255;
            }
            write_png_rgba(name, w * z, h * z, px.data());
        };
        if (box[4]) { save(out + "_old.png", 0, box[0], box[1], box[2], box[3], box[4]); save(out + "_new.png", 1, box[0], box[1], box[2], box[3], box[4]); }
        else { save(out + "_old.png", 0, 0, 0, W, H, 1); save(out + "_new.png", 1, 0, 0, W, H, 1); }
    }
    return 0;
}
