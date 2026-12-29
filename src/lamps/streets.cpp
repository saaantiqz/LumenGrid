// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "lamps/streets.h"

#include "lamps/placer.h"

#include <algorithm>
#include <array>

namespace lg::lamps {

namespace {
constexpr double kPi = 3.14159265358979;
constexpr double kMaxTurn = 35.0 * kPi / 180.0;  // a street goes on through a junction up to this turn
constexpr int kDirBins = 12;                     // street directions, 15 degrees each
constexpr int kCellsPerDeg = 96;                 // ~1.15 km cells: side streets are compared inside one of them

uint32_t mix32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}
float unit01(uint32_t h) { return (h >> 8) * (1.0f / 16777216.0f); }
uint64_t node_of(const scen::LL& q) { return ((uint64_t)(uint32_t)std::lround(q.lat * 1e5) << 32) | (uint32_t)std::lround(q.lon * 1e5); }
}  // namespace

Streets find_streets(const scen::TileNetworks& tn) {
    Streets st;
    const auto& chains = tn.dsf.chains;
    const auto& pts = tn.dsf.pts;
    const size_t n = chains.size();
    st.part.resize(n);
    if (!n) return st;
    std::vector<int8_t> cls(n, -1);  // -1: not a road
    std::vector<float> len(n, 0.0f);
    struct End { uint64_t node; uint32_t chain; float dx, dy; uint8_t end; };  // direction: out of the piece, through its end
    std::vector<End> ends;
    ends.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        const scen::Chain& c = chains[i];
        if (c.count < 2 || c.def >= tn.defs.size() || !tn.defs[c.def]) continue;
        const scen::RoadType* rt = tn.defs[c.def]->resolve(c.subtype);
        if (!rt || (!rt->cars && rt->lamps.empty())) continue;
        cls[i] = (int8_t)rt->cls;
        const scen::LL* p = &pts[c.first];
        const double kx = 111320.0 * std::cos(p[0].lat * kPi / 180.0), ky = 110574.0;
        double L = 0;
        for (uint32_t k = 1; k < c.count; ++k) L += std::hypot((p[k].lon - p[k - 1].lon) * kx, (p[k].lat - p[k - 1].lat) * ky);
        len[i] = (float)L;
        for (uint8_t e = 0; e < 2; ++e) {
            const scen::LL &a = e ? p[c.count - 1] : p[0], &b = e ? p[c.count - 2] : p[1];
            const double dx = (a.lon - b.lon) * kx, dy = (a.lat - b.lat) * ky, d = std::hypot(dx, dy);
            if (d > 0.01) ends.push_back({node_of(a), (uint32_t)i, (float)(dx / d), (float)(dy / d), e});
        }
    }
    // Which piece goes on at each end: the straightest pairs first.
    struct Link { int32_t chain = -1; uint8_t end = 0; };
    std::vector<std::array<Link, 2>> link(n);
    struct Pair { float dot; uint8_t a, b; };
    std::vector<Pair> pairs;
    const float min_dot = (float)-std::cos(kMaxTurn);
    // Those of one place side by side, in their old order: by 16 bits at a time (half a million ends, 10 times as fast as std::sort).
    {
        std::vector<End> other(ends.size());
        std::vector<uint32_t> first(65537);
        for (int shift = 0; shift < 64 && !ends.empty(); shift += 16) {
            std::fill(first.begin(), first.end(), 0);
            for (const End& e : ends) ++first[(size_t)(e.node >> shift & 0xFFFF) + 1];
            if (first[(size_t)(ends[0].node >> shift & 0xFFFF) + 1] == ends.size()) continue;  // all the same
            for (size_t i = 1; i < first.size(); ++i) first[i] += first[i - 1];
            for (const End& e : ends) other[first[(size_t)(e.node >> shift & 0xFFFF)]++] = e;
            ends.swap(other);
        }
    }
    for (size_t first = 0, past = 0; first < ends.size(); first = past) {
        while (past < ends.size() && ends[past].node == ends[first].node) ++past;
        const End* es = &ends[first];
        const size_t count = past - first;
        if (count < 2 || count > 32) continue;
        pairs.clear();
        for (uint8_t a = 0; a < count; ++a)
            for (uint8_t b = a + 1; b < count; ++b) {
                if (cls[es[a].chain] != cls[es[b].chain] || es[a].chain == es[b].chain) continue;
                const float dot = es[a].dx * es[b].dx + es[a].dy * es[b].dy;  // -1: straight on
                if (dot <= min_dot) pairs.push_back({dot, a, b});
            }
        std::sort(pairs.begin(), pairs.end(), [](const Pair& x, const Pair& y) { return x.dot != y.dot ? x.dot < y.dot : x.a != y.a ? x.a < y.a : x.b < y.b; });
        uint32_t used = 0;
        for (const Pair& p : pairs) {
            if (used & (1u << p.a | 1u << p.b)) continue;
            used |= 1u << p.a | 1u << p.b;
            link[es[p.a].chain][es[p.a].end] = {(int32_t)es[p.b].chain, es[p.b].end};
            link[es[p.b].chain][es[p.b].end] = {(int32_t)es[p.a].chain, es[p.a].end};
        }
    }
    std::vector<End>().swap(ends);
    // Walk each street from one end (rings: from any piece).
    std::vector<uint8_t> done(n, 0);
    std::vector<int8_t> street_cls;
    auto walk = [&](uint32_t c0, uint8_t in_end) {
        const uint32_t id = (uint32_t)st.length.size();
        double at = 0;
        int32_t c = (int32_t)c0;
        uint8_t in = in_end;  // the end we come in through
        while (c >= 0 && !done[c]) {
            done[c] = 1;
            StreetPart& p = st.part[c];
            p.street = id;
            p.from = (float)at;
            p.backwards = in == 1;
            at += len[c];
            const Link next = link[c][in ^ 1];
            c = next.chain;
            in = next.end;
        }
        st.length.push_back((float)at);
        street_cls.push_back(cls[c0]);
    };
    for (uint32_t i = 0; i < n; ++i)
        if (cls[i] >= 0 && !done[i]) for (uint8_t e = 0; e < 2; ++e) if (link[i][e].chain < 0 && !done[i]) walk(i, e);
    for (uint32_t i = 0; i < n; ++i) if (cls[i] >= 0 && !done[i]) walk(i, 0);

    // Rank: class first, then length (a little by chance, so equal blocks do not thin out in a pattern).
    const size_t ns = st.length.size();
    std::vector<float> weight(ns);
    for (uint32_t s = 0; s < ns; ++s) weight[s] = street_cls[s] * 1e7f + st.length[s] * (0.7f + 0.6f * unit01(mix32(s * 2654435761u + 77u)));

    // Distance between parallel streets when only those at least as important are counted: cell area over their
    // length in the cell. Main roads are counted in cells of ~4.6 km and motorways in ~18 km, as they are further apart.
    const double lat0 = std::floor(pts[chains[0].first].lat + 1e-9), lon0 = std::floor(pts[chains[0].first].lon + 1e-9);
    const double kxm = 111320.0 * std::cos((lat0 + 0.5) * kPi / 180.0);
    const int nx = std::max(16, (int)std::lround(kCellsPerDeg * std::cos((lat0 + 0.5) * kPi / 180.0) / 16.0) * 16);
    struct Bit { uint32_t cell; float weight; uint32_t street; float len; uint8_t bin; };
    std::vector<Bit> bits;
    std::vector<double> sum_gap(ns, 0.0), sum_block(ns, 0.0), sum_len(ns, 0.0);
    for (int lvl = 0; lvl < 3; ++lvl) {
        const int f = lvl == 0 ? 1 : lvl == 1 ? 4 : 16, min_cls = lvl == 0 ? -1 : lvl == 1 ? scen::ROAD_MAIN : scen::ROAD_MOTORWAY;
        const double area = (110574.0 / kCellsPerDeg * f) * (kxm / nx * f);
        bits.clear();
        for (size_t i = 0; i < n; ++i) {
            if (cls[i] < 0 || cls[i] < min_cls) continue;
            const scen::Chain& c = chains[i];
            const scen::LL* p = &pts[c.first];
            for (uint32_t k = 1; k < c.count; ++k) {
                const double dx = (p[k].lon - p[k - 1].lon) * kxm, dy = (p[k].lat - p[k - 1].lat) * 110574.0, d = std::hypot(dx, dy);
                if (d < 0.01) continue;
                double a = std::atan2(dx, dy);
                if (a < 0) a += kPi;
                const uint8_t bin = (uint8_t)((int)(a / kPi * kDirBins) % kDirBins);
                const int parts = std::max(1, (int)(d / 500.0));  // long straight pieces cross several cells
                for (int q = 0; q < parts; ++q) {
                    const double t = (q + 0.5) / parts;
                    const int cy = std::clamp((int)((p[k - 1].lat + (p[k].lat - p[k - 1].lat) * t - lat0) * kCellsPerDeg), 0, kCellsPerDeg - 1) / f;
                    const int cx = std::clamp((int)((p[k - 1].lon + (p[k].lon - p[k - 1].lon) * t - lon0) * nx), 0, nx - 1) / f;
                    const uint32_t cell = (uint32_t)cy << 16 | (uint32_t)cx;
                    if (!bits.empty() && bits.back().cell == cell && bits.back().street == st.part[i].street && bits.back().bin == bin) bits.back().len += (float)(d / parts);
                    else bits.push_back({cell, weight[st.part[i].street], st.part[i].street, (float)(d / parts), bin});
                }
            }
        }
        std::sort(bits.begin(), bits.end(), [](const Bit& a, const Bit& b) {
            return a.cell != b.cell ? a.cell < b.cell : a.weight != b.weight ? a.weight > b.weight : a.street != b.street ? a.street < b.street : a.bin < b.bin;
        });
        float cos2[kDirBins];
        for (int b = 0; b < kDirBins; ++b) { const double q = std::cos(b * kPi / kDirBins); cos2[b] = (float)(q * q); }
        auto parallel = [&](const std::array<double, kDirBins>& have, int bin) {
            double t = 0;
            for (int b = 0; b < kDirBins; ++b) t += have[b] * cos2[(b - bin + kDirBins) % kDirBins];
            return std::max(1.0, t);
        };
        const int8_t own = lvl == 0 ? 1 : lvl == 1 ? (int8_t)scen::ROAD_MAIN : (int8_t)scen::ROAD_MOTORWAY;
        for (size_t i = 0; i < bits.size();) {
            size_t e = i;
            std::array<double, kDirBins> have{}, all{};
            while (e < bits.size() && bits[e].cell == bits[i].cell) { all[bits[e].bin] += bits[e].len; ++e; }
            for (size_t a = i; a < e;) {
                size_t b = a;
                while (b < e && bits[b].street == bits[a].street) { have[bits[b].bin] += bits[b].len; ++b; }
                const uint32_t s = bits[a].street;
                if (lvl == 0 ? street_cls[s] <= own : street_cls[s] == own)
                    for (size_t q = a; q < b; ++q) {
                        sum_gap[s] += bits[q].len * std::log2(area / parallel(have, bits[q].bin));
                        sum_len[s] += bits[q].len;
                    }
                if (lvl == 0) for (size_t q = a; q < b; ++q) sum_block[s] += bits[q].len * std::log2(area / parallel(all, bits[q].bin));
                a = b;
            }
            i = e;
        }
        if (lvl == 0) for (size_t s = 0; s < ns; ++s) sum_block[s] /= std::max(1.0f, st.length[s]);
    }
    for (size_t i = 0; i < n; ++i) {
        if (cls[i] < 0) continue;
        StreetPart& p = st.part[i];
        p.block = gap_code(std::exp2(sum_block[p.street]));
        p.gap = std::max(p.block, sum_len[p.street] > 0 ? gap_code(std::exp2(sum_gap[p.street] / sum_len[p.street])) : p.block);
    }
    return st;
}

void number_lamps(std::vector<RoadLamp>& out, size_t from, const std::vector<LampSpot>& spots, size_t streets) {
    const size_t n = std::min(out.size() - from, spots.size());
    auto on_street = [](uint8_t k) { return k <= scen::LAMP_HIGHWAY || k == kKindLantern || k == kKindSecurity; };
    // Lamps of each street in order along it (counting sort by street, then by place).
    std::vector<uint32_t> start(streets + 1, 0), order;
    for (size_t i = 0; i < n; ++i) if (on_street(out[from + i].kind) && spots[i].street < streets) ++start[spots[i].street + 1];
    for (size_t s = 0; s < streets; ++s) start[s + 1] += start[s];
    order.resize(start[streets]);
    std::vector<uint32_t> fill(start.begin(), start.end() - 1);
    for (size_t i = 0; i < n; ++i) {
        RoadLamp& l = out[from + i];
        l.step = 0;
        if (on_street(l.kind) && spots[i].street < streets) { order[fill[spots[i].street]++] = (uint32_t)i; continue; }
        uint32_t h = mix32((uint32_t)std::lround(l.lat * 1e6) * 2654435761u ^ (uint32_t)std::lround(l.lon * 1e6));
        int k = l.kind == kKindHouse ? 0 : 1;  // house light goes a step earlier
        while (k < kMaxLampStep && (h & 1)) { ++k; h >>= 1; }
        l.step = (uint8_t)k;
    }
    for (size_t s = 0; s < streets; ++s) {
        const uint32_t a = start[s], e = start[s + 1];
        if (a == e) continue;
        std::sort(order.begin() + a, order.begin() + e, [&](uint32_t x, uint32_t y) { return spots[x].pos != spots[y].pos ? spots[x].pos < spots[y].pos : x < y; });
        // Marks every 25 m x 2^k from a point of its own per street; the lamp nearest to a mark carries it. Marks
        // of one size are also marks of all smaller sizes, so the sets are nested.
        const double phase = unit01(mix32((uint32_t)s * 0x9E3779B1u + 13u)) * kLampStepM * (1 << (kMaxLampStep - 1));
        const double p0 = spots[order[a]].pos + phase, p1 = spots[order[e - 1]].pos + phase;
        for (int k = 1; k <= kMaxLampStep; ++k) {
            // Only a lamp right at the mark counts, or every short street would keep one at any distance.
            const double S = kLampStepM * (1 << (k - 1)), reach = std::min(0.5 * S, 50.0);
            uint32_t j = a;
            for (double m = std::ceil((p0 - reach) / S) * S; m <= p1 + reach; m += S) {
                while (j + 1 < e && std::fabs(spots[order[j + 1]].pos + phase - m) <= std::fabs(spots[order[j]].pos + phase - m)) ++j;
                if (std::fabs(spots[order[j]].pos + phase - m) > reach) continue;
                RoadLamp& l = out[from + order[j]];
                l.step = std::max<uint8_t>(l.step, (uint8_t)k);
            }
        }
    }
}

}  // namespace lg::lamps
