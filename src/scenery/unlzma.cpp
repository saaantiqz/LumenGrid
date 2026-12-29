// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "scenery/unlzma.h"

#include <algorithm>
#include <cstring>

namespace lg::scen {
namespace {

typedef uint16_t Prob;
constexpr int kBits = 11;
constexpr uint32_t kOne = 1u << kBits;

// Everything that touches the range coder is made part of the one big loop: its three values then stay in registers.
#ifdef _MSC_VER
#define LG_INLINE __forceinline
#else
#define LG_INLINE inline __attribute__((always_inline))
#endif

struct Range {
    const uint8_t* p;
    const uint8_t* end;
    uint32_t range = 0xFFFFFFFFu, code = 0;
    uint32_t missing = 0;  // bytes wanted past the end
    LG_INLINE uint32_t byte() {
        if (p < end) return *p++;
        ++missing;
        return 0;
    }
    LG_INLINE void init() {
        byte();
        for (int i = 0; i < 4; ++i) code = (code << 8) | byte();
    }
    LG_INLINE void norm() {
        if (range < (1u << 24)) { range <<= 8; code = (code << 8) | byte(); }
    }
    LG_INLINE uint32_t bit(Prob& pr) {  // for what is mostly the same: the processor guesses it
        const uint32_t v = pr, bound = (range >> kBits) * v;
        if (code < bound) { range = bound; pr = Prob(v + ((kOne - v) >> 5)); norm(); return 0; }
        range -= bound; code -= bound; pr = Prob(v - (v >> 5));
        norm();
        return 1;
    }
    LG_INLINE uint32_t any(Prob& pr) {  // for what can be either: without a jump, as a wrong guess costs more than the bit
        const uint32_t v = pr, bound = (range >> kBits) * v, one = 0u - (uint32_t)(code >= bound);  // all ones: a 1
        range = bound + (one & (range - 2 * bound));
        code -= one & bound;
        pr = Prob(v + ((((kOne - v) >> 5) & ~one) - ((v >> 5) & one)));
        norm();
        return one & 1;
    }
    LG_INLINE uint32_t direct(int n) {
        uint32_t r = 0;
        while (n--) {
            range >>= 1;
            const uint32_t one = 0u - (uint32_t)(code >= range);
            code -= range & one;
            r = (r << 1) | (one & 1);
            norm();
        }
        return r;
    }
    LG_INLINE uint32_t tree(Prob* pr, int n) {
        uint32_t m = 1;
        for (int i = 0; i < n; ++i) m = (m << 1) | any(pr[m]);
        return m - (1u << n);
    }
    LG_INLINE uint32_t rtree(Prob* pr, int n) {
        uint32_t m = 1, r = 0;
        for (int i = 0; i < n; ++i) { const uint32_t b = any(pr[m]); m = (m << 1) | b; r |= b << i; }
        return r;
    }
};

struct LenCoder {
    Prob choice = kOne / 2, choice2 = kOne / 2;
    Prob low[16][8], mid[16][8], high[256];
    LenCoder() {
        for (auto& a : low) for (auto& x : a) x = kOne / 2;
        for (auto& a : mid) for (auto& x : a) x = kOne / 2;
        for (auto& x : high) x = kOne / 2;
    }
    LG_INLINE uint32_t decode(Range& rc, uint32_t ps) {
        if (!rc.bit(choice)) return rc.tree(low[ps], 3);
        if (!rc.bit(choice2)) return 8 + rc.tree(mid[ps], 3);
        return 16 + rc.tree(high, 8);
    }
};

}  // namespace

bool lzma_decode(const uint8_t* props, const uint8_t* in, size_t in_size, size_t out_size, std::vector<uint8_t>& out, std::string& err, size_t limit) {
    int d = props[0];
    if (d >= 9 * 5 * 5) { err = "bad LZMA properties"; return false; }
    const int lc = d % 9, lp = (d / 9) % 5, pb = d / 45;
    if (limit && limit < out_size) out_size = limit;
    out.clear();
    if (out_size / 8192 > in_size) { err = "bad LZMA size"; return false; }  // (it cannot pack that tightly: a broken header must not ask for that much memory)
    out.resize(out_size);

    std::vector<Prob> lit(size_t(0x300) << (lc + lp), Prob(kOne / 2));
    Prob is_match[12][16], is_rep[12], rep_g0[12], rep_g1[12], rep_g2[12], rep0_long[12][16];
    Prob slot[4][64], spec[115], align[16];
    for (auto& a : is_match) for (auto& x : a) x = kOne / 2;
    for (auto& a : rep0_long) for (auto& x : a) x = kOne / 2;
    for (int i = 0; i < 12; ++i) is_rep[i] = rep_g0[i] = rep_g1[i] = rep_g2[i] = kOne / 2;
    for (auto& a : slot) for (auto& x : a) x = kOne / 2;
    for (auto& x : spec) x = kOne / 2;
    for (auto& x : align) x = kOne / 2;
    LenCoder len_dec, rep_len_dec;

    Range rc{in, in + in_size};
    rc.init();
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
    int state = 0;
    const uint32_t pb_mask = (1u << pb) - 1, lp_mask = (1u << lp) - 1;
    uint8_t* const o = out.data();
    Prob* const lits = lit.data();
    size_t at = 0;
    auto fail = [&](const char* why) { out.clear(); err = why; return false; };
    while (at < out_size) {
        if (rc.missing) return fail("truncated LZMA stream");
        const uint32_t ps = (uint32_t)at & pb_mask;
        if (!rc.bit(is_match[state][ps])) {  // literal
            const uint32_t prev = at ? o[at - 1] : 0;
            Prob* pr = lits + size_t(0x300) * ((((uint32_t)at & lp_mask) << lc) + (prev >> (8 - lc)));
            uint32_t sym = 1;
            if (state >= 7) {
                if (rep0 >= at) return fail("bad LZMA distance");
                uint32_t mb = o[at - rep0 - 1], same = 0x100;  // same: 0x100 as long as the byte is like the one at rep0, then 0
                do {
                    mb <<= 1;
                    const uint32_t m = mb & same, b = rc.any(pr[same + m + sym]);
                    sym = (sym << 1) | b;
                    same &= b ? m : ~m;
                } while (sym < 0x100);
            } else
                do sym = (sym << 1) | rc.any(pr[sym]); while (sym < 0x100);
            o[at++] = uint8_t(sym);
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        uint32_t len;
        if (rc.bit(is_rep[state])) {
            if (!at) return fail("bad LZMA stream");
            if (!rc.bit(rep_g0[state])) {
                if (!rc.bit(rep0_long[state][ps])) {  // short rep: one byte at rep0
                    if (rep0 >= at) return fail("bad LZMA distance");
                    state = state < 7 ? 9 : 11;
                    o[at] = o[at - rep0 - 1];
                    ++at;
                    continue;
                }
            } else {
                uint32_t dist;
                if (!rc.bit(rep_g1[state])) dist = rep1;
                else {
                    if (!rc.bit(rep_g2[state])) dist = rep2;
                    else { dist = rep3; rep3 = rep2; }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = dist;
            }
            len = rep_len_dec.decode(rc, ps);
            state = state < 7 ? 8 : 11;
        } else {
            rep3 = rep2; rep2 = rep1; rep1 = rep0;
            len = len_dec.decode(rc, ps);
            state = state < 7 ? 7 : 10;
            const uint32_t s = rc.tree(slot[len < 3 ? len : 3], 6);
            if (s < 4) rep0 = s;
            else {
                const int nd = int(s >> 1) - 1;
                uint32_t dist = (2 | (s & 1)) << nd;
                if (s < 14) dist += rc.rtree(&spec[dist - s], nd);
                else {
                    dist += rc.direct(nd - 4) << 4;
                    dist += rc.rtree(align, 4);
                }
                rep0 = dist;
                if (rep0 == 0xFFFFFFFFu) break;  // end marker
            }
        }
        if (rep0 >= at) return fail("bad LZMA distance");
        const size_t n = std::min<size_t>(len + 2, out_size - at), back = (size_t)rep0 + 1;
        uint8_t* to = o + at;
        if (back >= n) std::memcpy(to, to - back, n);
        else for (size_t k = 0; k < n; ++k) to[k] = to[k - (ptrdiff_t)back];
        at += n;
    }
    out.resize(at);
    return true;
}

// ---- 7z container -------------------------------------------------------------------------------
namespace {
struct Rd {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    uint8_t u8() { if (p < end) return *p++; ok = false; return 0; }
    uint64_t num() {  // 7z variable-length number
        uint8_t first = u8(), mask = 0x80;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            if (!(first & mask)) return v | (uint64_t(first & (mask - 1)) << (8 * i));
            v |= uint64_t(u8()) << (8 * i);
            mask >>= 1;
        }
        return v;
    }
    void skip(uint64_t n) { if (uint64_t(end - p) >= n) p += n; else ok = false; }
};
}  // namespace

bool is_7z(const uint8_t* d, size_t n) { return n >= 32 && std::memcmp(d, "7z\xBC\xAF\x27\x1C", 6) == 0; }

bool un7z(const uint8_t* data, size_t size, std::vector<uint8_t>& out, std::string& err, size_t limit) {
    if (!is_7z(data, size)) { err = "not a 7z archive"; return false; }
    uint64_t off, len;
    std::memcpy(&off, data + 12, 8);
    std::memcpy(&len, data + 20, 8);
    if (off > size - 32 || len > size - 32 - off) { err = "bad 7z header position"; return false; }
    Rd r{data + 32 + off, data + 32 + off + len};
    uint8_t id = r.u8();
    if (id == 0x17) { err = "7z archive with a compressed header (not supported)"; return false; }
    if (id != 0x01 || r.u8() != 0x04) { err = "unexpected 7z header"; return false; }
    uint64_t pack_pos = 0, pack_size = 0, unpack_size = 0;
    uint8_t props[5] = {};
    bool have_props = false;
    for (;;) {
        uint8_t t = r.u8();
        if (!r.ok) { err = "truncated 7z header"; return false; }
        if (t == 0x00) break;
        if (t == 0x06) {  // PackInfo
            pack_pos = r.num();
            uint64_t n = r.num();
            for (uint8_t u; (u = r.u8()) != 0x00 && r.ok;) {
                if (u == 0x09) { for (uint64_t i = 0; i < n; ++i) { uint64_t v = r.num(); if (!i) pack_size = v; } }
                else { err = "unexpected 7z pack info"; return false; }
            }
        } else if (t == 0x07) {  // UnpackInfo
            if (r.u8() != 0x0B) { err = "unexpected 7z unpack info"; return false; }
            uint64_t folders = r.num();
            if (folders != 1 || r.u8() != 0) { err = "7z archive with several folders (not supported)"; return false; }
            uint64_t coders = r.num();
            if (coders != 1) { err = "7z archive with several coders (not supported)"; return false; }
            uint8_t flags = r.u8();
            int idsz = flags & 15;
            uint32_t cid = 0;
            for (int i = 0; i < idsz; ++i) cid = (cid << 8) | r.u8();
            if (flags & 0x10) { err = "complex 7z coder (not supported)"; return false; }
            if (flags & 0x20) {
                uint64_t np = r.num();
                for (uint64_t i = 0; i < np; ++i) { uint8_t b = r.u8(); if (i < 5) props[i] = b; }
                have_props = np >= 5;
            }
            if (cid != 0x030101) { err = "7z coder is not LZMA (not supported)"; return false; }
            if (r.u8() != 0x0C) { err = "unexpected 7z unpack info"; return false; }
            unpack_size = r.num();
            for (uint8_t u; (u = r.u8()) != 0x00 && r.ok;) {
                if (u == 0x0A) { uint8_t all = r.u8(); if (all) r.skip(4); else { err = "unexpected 7z CRC table"; return false; } }
                else { err = "unexpected 7z unpack info"; return false; }
            }
        } else if (t == 0x08) {  // SubStreamsInfo: single file, nothing we need
            break;
        } else { err = "unexpected 7z streams info"; return false; }
    }
    if (!have_props || !pack_size || !unpack_size) { err = "incomplete 7z header"; return false; }
    if (pack_pos > size - 32 || pack_size > size - 32 - pack_pos) { err = "bad 7z pack position"; return false; }
    return lzma_decode(props, data + 32 + pack_pos, (size_t)pack_size, (size_t)unpack_size, out, err, limit);
}

}  // namespace lg::scen
