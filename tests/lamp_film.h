// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Films what the stand-in for X-Plane shows, lamp by lamp, and works out afterwards how much of the light changed from one
// frame to the next without the camera being the reason: lamps that come and go, or get brighter and dimmer, because a
// piece got another file or handed over to others. Included by test_flight.cpp, after the plugin itself.
#include <unordered_map>

namespace film {
constexpr int kSample = 32;  // lamps with a random byte below this: 1 in 8
struct File {  // a light file X-Plane was asked to load
    std::shared_ptr<const spike::PieceSrc> src;
    spike::FarView view;
    int band, cell;
    double near_m;  // not drawn closer than this (to its middle)
    float box[4];
    int fine;       // LightFx::fine
    struct Lamp { uint32_t id; float s; uint8_t group, corner, turn; };  // how bright it looks
    std::vector<Lamp> lamps;
};
struct Shown { int file; float dusk, share[4], off; };
struct Frame { Vec3 cam; double reach; std::vector<Shown> shown; };
std::vector<File> files;
// Is a lamp off because the city is seen flat?
bool goes_off(const File::Lamp& l, const Shown& s) { return s.off * 8 > l.turn / 2 + 0.5f || spike::off_at(l.turn, s.share[l.corner], files[s.file].fine); }
std::unordered_map<const void*, int> file_of;
std::vector<Frame> frames;

// Without the glow: it makes up for X-Plane's own light on the ground, so nobody sees it change (test_flight measures it).
void no_glow(spike::FarView& v) {
    if (!v.round) { v.mid = v.also[v.n_also++] = {(float)v.x, (float)v.y, (float)v.z}; v.round = true; }
    v.x = v.z = 0; v.y = 1e6;  // from straight above there is none
    v.states = spike::kGlowNear;
}
void loaded(const void* obj, void* ref) {
    const LoadRef& r = *(const LoadRef*)ref;
    const Cell& c = g_cells[r.cell];
    File f;
    f.src = c.src; f.band = r.band; f.cell = r.cell;
    f.near_m = r.band <= 1 ? kXpLampLodM + c.radius : 0;
    f.view = r.band == kLeanBand ? full_view(c) : written_view(c, far_view(c));  // (a lean file: the same lamps, their light on fewer; test_spike_b)
    f.fine = r.band == kLeanBand ? r.lean.glow.fine : r.far_file.fine;
    no_glow(f.view);
    cell_box(c, f.box);
    if (r.band == kLeanBand && r.lean.flat > 0) { f.view.flat = r.lean.flat; f.view.flat_at = in_frame(c, (r.lean.from + r.lean.to) * 0.5 - c.at); }
    file_of[obj] = (int)files.size();
    files.push_back(std::move(f));
}
void shoot() {
    Frame f{g_cam_ecef, g_vis_radius, {}};
    auto one = [&](const Cell& c, XPLMInstanceRef inst) {
        const fake::Placed& p = fake::placed(inst);
        const auto it = file_of.find(p.obj);
        if (it == file_of.end()) return;
        const Vec3 m = geo::to_ecef(c.lat, c.lon, c.h) - g_cam_ecef;
        if (m.dot(m) < files[it->second].near_m * files[it->second].near_m) return;
        f.shown.push_back({it->second, p.value[0], {p.value[3], p.value[4], p.value[5], p.value[6]}, p.value[7]});
    };
    for (int ci : g_live) if (!g_cells[ci].hidden) one(g_cells[ci], g_cells[ci].inst);
    for (const Dissolve& d : g_dissolves)
        for (const Ghost& g : d.out) if (g_cells[g.cell].gen == g.gen) one(g_cells[g.cell], g.inst);
    frames.push_back(std::move(f));
}

template <class F> void parallel(size_t n, F f) {
    std::atomic<size_t> next{0};
    std::vector<std::thread> t;
    for (int k = 0; k < 8; ++k) t.emplace_back([&] { for (size_t i; (i = next++) < n;) f(i); });
    for (auto& x : t) x.join();
}
inline float seen(float cd) { return std::pow(cd, 0.55f); }  // how bright X-Plane's dots look (docs/07)

struct Lamp { Vec3 at; const spike::PieceSrc* src; spike::LodLight l; int block; };
struct Result {
    double change = 0, needed = 0;  // share of the light that changes in a second; and with files that are always up to date
    double flips = 0;               // blocks (1.5 km) of which over 15 % changes in a single frame, per second, share of the light
    double pops = 0, again = 0, over = 0;  // of `change`: lamps that came or went; got brighter or dimmer in a new file of the same piece; and as another piece took over
    double dark = 0, bright = 0;    // share of the light in blocks under 0.6 x and over 1.6 x of what it should be
    size_t lamps = 0;
};
std::vector<Lamp> lamps;
std::unordered_map<uint64_t, std::vector<uint32_t>> lamp_grid;
std::unordered_map<uint64_t, int> block_grid;

void develop() {  // which lamps the files hold, by name
    static size_t done = 0;
    struct Raw { std::vector<spike::LodLight> in, out; };
    std::vector<Raw> raw(files.size() - done);
    parallel(raw.size(), [&](size_t i) {
        const File& f = files[done + i];
        Raw& r = raw[i];
        for (const auto& l : spike::piece_lights(*f.src)) if (l.rnd < kSample && l.rnd) r.in.push_back(l);
        if (is_far(f.band)) spike::far_lights(r.in, f.view, r.out);
        else r.out = r.in;
    });
    for (size_t i = 0; i < raw.size(); ++i) {
        File& f = files[done + i];
        Vec3 e, n, u;
        geo::enu_axes(f.src->lat, f.src->lon, e, n, u);
        const Vec3 O = geo::to_ecef(f.src->lat, f.src->lon, f.src->h);
        size_t k = 0;
        for (const auto& l : raw[i].out) {
            while (raw[i].in[k].x != l.x || raw[i].in[k].z != l.z) ++k;  // out is in the order of in
            const Vec3 at = O + e * l.x + u * l.y - n * l.z;
            const int gx = (int)std::floor(at.x / 8), gy = (int)std::floor(at.y / 8), gz = (int)std::floor(at.z / 8);
            int id = -1;
            for (int a = -1; a <= 1 && id < 0; ++a) for (int b = -1; b <= 1 && id < 0; ++b) for (int c = -1; c <= 1 && id < 0; ++c) {
                const auto it = lamp_grid.find((uint64_t)(gx + a) * 73856093u ^ (uint64_t)(gy + b) * 19349663u ^ (uint64_t)(gz + c) * 83492791u);
                if (it == lamp_grid.end()) continue;
                for (uint32_t q : it->second) { const Vec3 m = lamps[q].at - at; if (lamps[q].l.rnd == l.rnd && m.dot(m) < 16) { id = (int)q; break; } }
            }
            if (id < 0) {
                id = (int)lamps.size();
                lamp_grid[(uint64_t)gx * 73856093u ^ (uint64_t)gy * 19349663u ^ (uint64_t)gz * 83492791u].push_back(id);
                double la, lo, h;
                geo::from_ecef(at, la, lo, h);
                const int bi = block_grid.emplace((uint64_t)(int)std::floor((la + 90) * 64) << 32 | (uint32_t)(int)std::floor((lo + 180) * 64), (int)block_grid.size()).first->second;
                lamps.push_back({at, f.src.get(), raw[i].in[k], bi});
            }
            f.lamps.push_back({(uint32_t)id, seen(l.cd), (uint8_t)spike::dusk_group(l), (uint8_t)spike::glow_corner(l, f.box), (uint8_t)spike::off_turn(l)});
            ++k;
        }
    }
    done = files.size();
}

Result watch(size_t from, size_t to, double fps) {
    develop();
    Result r;
    const size_t nf = to - from, nl = lamps.size(), nb = block_grid.size();
    if (nf < 2) return r;
    // What is shown, and what should be, of every lamp in every frame.
    std::vector<std::vector<float>> has(nf, std::vector<float>(nl)), want(nf, std::vector<float>(nl));
    std::vector<std::vector<int>> by(nf, std::vector<int>(nl, -1));
    std::unordered_map<const spike::PieceSrc*, std::vector<uint32_t>> by_src;
    for (uint32_t i = 0; i < nl; ++i) by_src[lamps[i].src].push_back(i);
    parallel(nf, [&](size_t i) {
        const Frame& f = frames[from + i];
        for (const Shown& s : f.shown) {
            for (const auto& l : files[s.file].lamps) {
                const float on = (l.group + 0.5f) / spike::kDuskGroups;
                if (s.dusk <= on || s.dusk >= spike::kLeaving + on || goes_off(l, s)) continue;
                { has[i][l.id] += l.s; by[i][l.id] = s.file; }
            }
        }
        std::vector<spike::LodLight> in, out;
        for (const auto& [src, ids] : by_src) {
            Vec3 e, n, u;
            geo::enu_axes(src->lat, src->lon, e, n, u);
            const Vec3 d = f.cam - geo::to_ecef(src->lat, src->lon, src->h);
            spike::FarView v;
            v.x = d.dot(e); v.y = d.dot(u); v.z = -d.dot(n); v.n_also = 0;
            v.alpha = g_qspec.alpha; v.rows = g_qspec.rows; v.power = g_far_power; v.wide = g_wide;
            v.flat = 1; v.flat_at = {(float)v.x, (float)v.y, (float)v.z};
            no_glow(v);
            in.clear();
            for (uint32_t q : ids) in.push_back(lamps[q].l);
            spike::far_lights(in, v, out);
            size_t k = 0;
            for (const auto& l : out) { while (in[k].x != l.x || in[k].z != l.z) ++k; want[i][ids[k]] = seen(l.cd); ++k; }
        }
    });
    r.lamps = nl;
    std::vector<Result> part(nf);
    parallel(nf - 1, [&](size_t j) {
        const size_t i = j + 1;
        const Frame& f = frames[from + i];
        std::vector<double> now(nb), diff(nb), should(nb);
        double sum = 0, sum_w = 0, ch = 0, ch_w = 0, pop = 0, again = 0;
        for (uint32_t q = 0; q < nl; ++q) {
            const float a = has[j][q], b = has[i][q], c = want[j][q], d = want[i][q];
            if (a + b + c + d == 0) continue;
            const Vec3 m = lamps[q].at - f.cam;
            const double d2 = m.dot(m), dist = std::sqrt(d2);
            if (dist < (lamps[q].l.step == 255 ? 4500 : 1500) || dist > 0.9 * f.reach) continue;  // closer: X-Plane's own lamps, cars and houses take part
            const double w = std::pow(d2, -0.55) * std::exp(-dist / 60000);
            sum += b * w; sum_w += d * w; ch += std::fabs(b - a) * w; if (a == 0 || b == 0) pop += std::fabs(b - a) * w; else if (files[by[j][q]].cell == files[by[i][q]].cell) again += std::fabs(b - a) * w; ch_w += std::fabs(d - c) * w;
            now[lamps[q].block] += b * w; diff[lamps[q].block] += std::fabs(b - a) * w; should[lamps[q].block] += d * w;
        }
        Result& o = part[i];
        o.pops = pop / std::max(sum, 1e-9); o.again = again / std::max(sum, 1e-9);
        o.change = ch / std::max(sum, 1e-9); o.needed = ch_w / std::max(sum_w, 1e-9);
        for (size_t k = 0; k < nb; ++k) {
            if (should[k] <= 0) continue;
            if (diff[k] > 0.15 * should[k]) o.flips += should[k] / sum_w;
            if (now[k] < 0.6 * should[k]) o.dark += should[k] / sum_w;
            if (now[k] > 1.6 * should[k]) o.bright += should[k] / sum_w;
        }
    });
    for (const Result& p : part) { r.pops += p.pops; r.again += p.again; r.change += p.change; r.needed += p.needed; r.flips += p.flips; r.dark += p.dark; r.bright += p.bright; }
    const double n = (double)(nf - 1);
    r.pops *= 100 * fps / n; r.again *= 100 * fps / n; r.change *= 100 * fps / n; r.over = r.change - r.pops - r.again; r.needed *= 100 * fps / n; r.flips *= fps / n; r.dark *= 100 / n; r.bright *= 100 / n;
    return r;
}
}  // namespace film
