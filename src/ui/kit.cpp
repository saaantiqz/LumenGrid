// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/kit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace ui {
namespace {

const char* next_char(const char* s) {
    ++s;
    while ((*s & 0xC0) == 0x80) ++s;
    return s;
}
// Top of the text so that its capitals are centred on cy; the baseline lands on a whole pixel.
float top_for(const Ui& u, Weight w, float px, float cy) {
    ImFontBaked* b = u.fonts->face[w]->GetFontBaked(px);
    const float cap = 0.70f * px / u.fonts->em[w];
    return std::round(cy + cap / 2) - std::round(b->Ascent);
}
float digit_w(const Ui& u, Weight w, float px) {
    float m = 0;
    char c[2] = {'0', 0};
    for (; c[0] <= '9'; ++c[0]) m = std::max(m, text_size(*u.fonts, w, px, c).x);
    return std::ceil(m);
}
// Each digit in the middle of the same room; everything else at its own width.
template <class F>
float each_char(const Ui& u, Weight w, float px, const char* s, bool tabular, float extra, F f) {
    const float dw = tabular ? digit_w(u, w, px) : 0;
    float x = 0;
    while (*s) {
        const char* e = next_char(s);
        const float cw = u.fonts->face[w]->CalcTextSizeA(px, 1e9f, 0, s, e).x;
        const bool digit = tabular && *s >= '0' && *s <= '9';
        f(x + (digit ? (dw - cw) / 2 : 0), s, e);
        x += (digit ? dw : cw) + extra;
        s = e;
    }
    return x - (x > 0 ? extra : 0);
}

struct Wheel { ImGuiID owner = 0; double last = -1; };
Wheel g_wheel;
constexpr ImGuiID kPage = 1;
// Who gets the wheel: whatever was under the pointer when the scrolling began, until it pauses.
bool wheel_for(ImGuiID me, bool hovered) {
    if (!hovered || ImGui::GetIO().MouseWheel == 0) return false;
    const double t = ImGui::GetTime();
    if (t - g_wheel.last > 0.4 || t < g_wheel.last || !g_wheel.owner) g_wheel.owner = me;
    if (g_wheel.owner != me) return false;
    g_wheel.last = t;
    return true;
}

// Recolours what was drawn since `from` (in white): a..b between two points; keeps the soft edges.
void shade(ImDrawList* dl, int from, ImVec2 p, ImVec2 q, ImU32 a, ImU32 b) {
    const float dx = q.x - p.x, dy = q.y - p.y, l2 = std::max(1e-3f, dx * dx + dy * dy);
    for (int i = from; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        const ImU32 c = mix(a, b, std::clamp(((v.pos.x - p.x) * dx + (v.pos.y - p.y) * dy) / l2, 0.0f, 1.0f));
        const ImU32 alpha = ((c >> IM_COL32_A_SHIFT) * (v.col >> IM_COL32_A_SHIFT) + 127) / 255;
        v.col = (c & ~IM_COL32_A_MASK) | alpha << IM_COL32_A_SHIFT;
    }
}
void amber_fill(Ui& u, Rect r, float radius, float x_end) {  // deeper on the left, lighter towards x_end
    const int from = u.dl->VtxBuffer.Size;
    box(u, r, radius, IM_COL32_WHITE);
    shade(u.dl, from, {r.x0, 0}, {x_end, 0}, IM_COL32(0xE8, 0x9C, 0x35, 255), IM_COL32(0xFA, 0xCB, 0x80, 255));
}

}  // namespace

ImU32 mix(ImU32 a, ImU32 b, float t) {
    ImU32 o = 0;
    for (int k = 0; k < 32; k += 8) o |= (ImU32)std::lround(((a >> k) & 255) * (1 - t) + ((b >> k) & 255) * t) << k;
    return o;
}
float fade(const char* id, bool on) {
    float* v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(id), on ? 1.0f : 0.0f);
    const float step = ImGui::GetIO().DeltaTime / 0.12f;
    *v = on ? std::min(1.0f, *v + step) : std::max(0.0f, *v - step);
    return *v * *v * (3 - 2 * *v);
}

float width(const Ui& u, Weight w, float em, const char* s) { return text_size(*u.fonts, w, font_px(*u.fonts, w, em * u.s), s).x; }
void label(Ui& u, Weight w, float em, float x, float cy, ImU32 color, const char* s, float align) {
    const float px = font_px(*u.fonts, w, em * u.s);
    if (align > 0) x -= text_size(*u.fonts, w, px, s).x * align;
    text(u.dl, *u.fonts, w, px, {x, top_for(u, w, px, cy)}, color, s);
}
void number(Ui& u, Weight w, float em, float x, float cy, ImU32 color, const char* s, float align) {
    const float px = font_px(*u.fonts, w, em * u.s), y = top_for(u, w, px, cy);
    auto none = [](float, const char*, const char*) {};
    if (align > 0) x -= each_char(u, w, px, s, true, 0, none) * align;
    x = std::round(x);
    each_char(u, w, px, s, true, 0, [&](float dx, const char* a, const char* e) { u.dl->AddText(u.fonts->face[w], px, {x + dx, y}, color, a, e); });
}
float paragraph(Ui& u, Weight w, float em, float x, float y, float max_w, ImU32 color, const char* s, bool draw) {
    const float px = font_px(*u.fonts, w, em * u.s), lh = std::round(em * u.s * 1.45f);
    ImFont* f = u.fonts->face[w];
    float h = 0;
    while (*s) {
        const char* nl = std::strchr(s, '\n');
        const char* end = f->CalcWordWrapPosition(px, s, nl ? nl : s + std::strlen(s), max_w);
        if (end == s && *s != '\n') end = next_char(s);
        if (draw) u.dl->AddText(f, px, {std::round(x), top_for(u, w, px, y + h + lh / 2)}, color, s, end);
        h += lh;
        s = end;
        while (*s == ' ') ++s;
        if (*s == '\n') ++s;
    }
    return h;
}
void caps(Ui& u, float x, float cy, const char* s) {
    std::string t;
    for (const char* c = s; *c; ++c) t += (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
    const float px = font_px(*u.fonts, kMedium, 10.5f * u.s), y = top_for(u, kMedium, px, cy);
    each_char(u, kMedium, px, t.c_str(), false, 0.06f * 10.5f * u.s,
              [&](float dx, const char* a, const char* e) { u.dl->AddText(u.fonts->face[kMedium], px, {std::round(x) + dx, y}, col::kDim, a, e); });
}
void line_icon(Ui& u, Icon i, float cx, float cy, float size, ImU32 color) { icon(u.dl, *u.fonts, i, {cx, cy}, size * u.s, std::max(1.0f, 1.4f * u.s), color); }

// ---- controls ----
Hit hit(Ui&, const char* id, Rect r, bool enabled) {
    ImGui::SetCursorScreenPos({r.x0, r.y0});
    const bool c = ImGui::InvisibleButton(id, {std::max(1.0f, r.w()), std::max(1.0f, r.h())});
    if (!enabled) return {false, false, false};
    return {c, ImGui::IsItemHovered(), ImGui::IsItemActive()};
}
void box(Ui& u, Rect r, float radius, ImU32 color, ImU32 border) {
    u.dl->AddRectFilled({r.x0, r.y0}, {r.x1, r.y1}, color, u.P(radius));
    if (border) u.dl->AddRect({r.x0, r.y0}, {r.x1, r.y1}, border, u.P(radius), std::max(1.0f, std::floor(u.s)));
}
void card(Ui& u, Rect r) {
    box(u, r, 10, col::kGlass);
    const int from = u.dl->VtxBuffer.Size;
    u.dl->AddRect({r.x0, r.y0}, {r.x1, r.y1}, IM_COL32_WHITE, u.P(10), std::max(1.0f, std::floor(u.s)));
    shade(u.dl, from, {0, r.y0}, {0, r.y0 + std::min(r.h(), u.P(70))}, IM_COL32(0xFF, 0xD2, 0x96, 44), IM_COL32(0xFF, 0xE8, 0xCC, 12));
}
void title(Ui& u, float em, float x, float cy, const char* s) {
    const int from = u.dl->VtxBuffer.Size;
    label(u, kBold, em, x, cy, IM_COL32_WHITE, s);
    const float w = width(u, kBold, em, s);
    shade(u.dl, from, {x + w * 0.25f, 0}, {x + w, 0}, col::kText, col::kCream);
}
void backdrop(Ui& u, float side) {
    const float W = u.size.x, H = u.size.y, r = u.P(12);
    u.dl->AddRectFilled({0, 0}, {side, H}, col::kSidebar, r, ImDrawFlags_RoundTopLeft | ImDrawFlags_RoundBottomLeft);
    u.dl->AddRectFilled({side, 0}, {W, H}, col::kMain, r, ImDrawFlags_RoundTopRight | ImDrawFlags_RoundBottomRight);
    // The glow, strongest just outside the bottom right corner. A net of coloured points; its rows get shorter in the
    // round corners, so nothing sticks out.
    constexpr int kCols = 28, kRows = 20, kCorner = 6;
    float ys[kRows + 2 * kCorner + 1];
    int rows = 0;
    for (int i = 0; i < kCorner; ++i) ys[rows++] = r * i / kCorner;
    for (int i = 0; i <= kRows; ++i) ys[rows++] = r + (H - 2 * r) * i / kRows;
    for (int i = 1; i <= kCorner; ++i) ys[rows++] = H - r + r * i / kCorner;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    u.dl->PrimReserve((rows - 1) * kCols * 6, rows * (kCols + 1));
    const ImDrawIdx base = (ImDrawIdx)u.dl->_VtxCurrentIdx;
    for (int j = 0; j < rows; ++j) {
        const float y = ys[j], d = std::max(0.0f, std::max(r - y, y - (H - r)));
        const float inset = r - std::sqrt(std::max(0.0f, r * r - d * d));
        for (int i = 0; i <= kCols; ++i) {
            const float x = inset + (W - 2 * inset) * i / kCols;
            const float ex = (x / W - 1.02f) / 0.42f, ey = (y / H - 1.08f) / 0.50f;
            u.dl->PrimWriteVtx({x, y}, uv, IM_COL32(0xB0, 0x70, 0x2A, (int)std::lround(std::max(0.0f, 156 * std::exp(-(ex * ex + ey * ey)) - 6))));
        }
    }
    for (int j = 0; j + 1 < rows; ++j)
        for (int i = 0; i < kCols; ++i) {
            const int a = base + j * (kCols + 1) + i, b = a + kCols + 1;
            for (int k : {a, a + 1, b + 1, a, b + 1, b}) u.dl->PrimWriteIdx((ImDrawIdx)k);
        }
    film_grain(u.dl, *u.fonts, {r, 0}, {W - r, r});
    film_grain(u.dl, *u.fonts, {0, r}, {W, H - r});
    film_grain(u.dl, *u.fonts, {r, H - r}, {W - r, H});
    // Thin edge, amber towards the glow.
    const int from = u.dl->VtxBuffer.Size;
    u.dl->AddRect({0, 0}, {W, H}, IM_COL32_WHITE, r, std::max(1.0f, std::floor(u.s)));
    shade(u.dl, from, {W * 0.25f, 0}, {W, H * 0.6f}, IM_COL32(0xFF, 0xF0, 0xE0, 18), IM_COL32(0xF5, 0xB1, 0x4C, 120));
}
bool button(Ui& u, const char* id, Rect r, const char* t, bool enabled, Icon ic) {
    const Hit h = hit(u, id, r, enabled);
    ImU32 bg = mix(col::kGlassButton, col::kGlassHot, fade(id, h.hovered && !h.held));
    if (h.held) bg = col::kGlass;
    const ImU32 fg = enabled ? col::kText : IM_COL32(0x6A, 0x6A, 0x6A, 255);
    box(u, r, 8, bg);
    const float tw = width(u, kSemiBold, 13, t), iw = ic == Icon::kCount ? 0 : u.P(24);
    const float x = std::round(r.cx() - (tw + iw) / 2);
    if (iw) line_icon(u, ic, x + u.P(8), r.cy(), 16, enabled ? col::kMenuText : fg);
    label(u, kSemiBold, 13, x + iw, r.cy(), fg, t);
    return h.clicked;
}
bool icon_button(Ui& u, const char* id, Rect r, Icon ic, float size, ImU32 color) {
    const Hit h = hit(u, id, r);
    const float t = fade(id, h.hovered);
    if (t > 0) box(u, r, 8, mix(col::kNoGlass, h.held ? col::kGlassHot : col::kGlassButton, t));
    line_icon(u, ic, r.cx(), r.cy(), size, mix(color, col::kText, t));
    return h.clicked;
}
bool toggle(Ui& u, const char* id, float x1, float cy, bool& on) {
    const Rect r{x1 - u.P(36), cy - u.P(10), x1, cy + u.P(10)};
    const Hit h = hit(u, id, {r.x0 - u.P(4), r.y0 - u.P(6), r.x1 + u.P(4), r.y1 + u.P(6)});
    if (h.clicked) on = !on;
    char f[80];
    std::snprintf(f, sizeof f, "%s/on", id);
    const float t = fade(f, on), hot = fade(id, h.hovered);
    const ImU32 off = mix(IM_COL32(0x42, 0x42, 0x42, 255), IM_COL32(0x50, 0x50, 0x50, 255), hot);
    box(u, r, 10, mix(off, col::kAmber, t));
    u.dl->AddCircleFilled({r.x0 + u.P(10) + (r.w() - u.P(20)) * t, r.cy()}, u.P(14) / 2 + (h.held ? 0.5f * u.s : 0), mix(col::kMenuText, col::kText, std::max(t, hot)), 32);
    return h.clicked;
}
bool segments(Ui& u, const char* id, Rect r, const char* const* names, int n, int& sel) {
    box(u, r, 8, IM_COL32(0, 0, 0, 80));
    const float gap = u.P(3), w = (r.w() - gap * 2) / n;
    bool changed = false;
    for (int i = 0; i < n; ++i) {
        const Rect c{std::round(r.x0 + gap + w * i), r.y0 + gap, std::round(r.x0 + gap + w * (i + 1)), r.y1 - gap};
        char b[80];
        std::snprintf(b, sizeof b, "%s/%d", id, i);
        const Hit h = hit(u, b, c);
        if (h.clicked && sel != i) { sel = i; changed = true; }
        const float hot = fade(b, h.hovered || h.held);
        std::snprintf(b, sizeof b, "%s/%d/on", id, i);
        const float t = fade(b, sel == i);
        if (t > 0) box(u, c, 6, mix(col::kNoGlass, col::kGlassHot, t));
        label(u, sel == i ? kSemiBold : kMedium, 13, c.cx(), c.cy(), mix(mix(col::kMenuText, col::kText, hot), col::kText, t), names[i], 0.5f);
    }
    return changed;
}
bool nav_item(Ui& u, const char* id, Rect r, Icon ic, const char* t, bool selected) {
    const Hit h = hit(u, id, r);
    char b[80];
    std::snprintf(b, sizeof b, "%s/on", id);
    const float hot = fade(id, h.hovered), on = fade(b, selected);
    if (std::max(hot * 0.5f, on) > 0) box(u, r, 8, mix(col::kNoGlass, h.held ? col::kGlassHot : IM_COL32(0xFF, 0xF6, 0xEA, 20), std::max(hot * 0.6f, on)));
    const float k = std::max(on, hot * 0.7f);
    line_icon(u, ic, r.x0 + u.P(21), r.cy(), 18, mix(col::kIcon, col::kText, k));
    label(u, selected ? kSemiBold : kMedium, 13, r.x0 + u.P(42), r.cy(), mix(col::kMenuText, col::kText, k), t);
    return h.clicked;
}
bool slider(Ui& u, const char* id, Rect r, int& v, int lo, int hi, int def) {
    const Hit h = hit(u, id, {r.x0 - u.P(8), r.y0, r.x1 + u.P(8), r.y1});
    const ImGuiID me = ImGui::GetItemID();
    const int before = v;
    const float knob = u.P(16) / 2, a = r.x0 + knob, b = r.x1 - knob;
    static ImGuiID reset = 0;  // the drag that follows a double-click must not move it away again
    if (h.hovered && ImGui::IsMouseDoubleClicked(0)) { v = def; reset = me; }
    else if (h.held && reset != me) v = lo + (int)std::lround(std::clamp((ImGui::GetIO().MousePos.x - a) / (b - a), 0.0f, 1.0f) * (hi - lo));
    if (!h.held && reset == me) reset = 0;
    if (wheel_for(me, h.hovered)) v += (int)std::lround(ImGui::GetIO().MouseWheel) * std::max(1, (int)std::lround((hi - lo) / 50.0));
    v = std::clamp(v, lo, hi);
    const float x = a + (b - a) * (float)(v - lo) / (float)(hi - lo), cy = r.cy(), t = u.P(4) / 2;
    const float hot = fade(id, h.hovered || h.held);
    box(u, {r.x0, cy - t, r.x1, cy + t}, 2, IM_COL32(0xFF, 0xF6, 0xEA, 38));
    amber_fill(u, {r.x0, cy - t, x, cy + t}, 2, r.x1);
    if (hot > 0) u.dl->AddCircleFilled({x, cy}, knob + u.P(5) * hot, IM_COL32(255, 255, 255, (int)(28 * hot)), 32);
    u.dl->AddCircleFilled({x, cy}, knob, col::kText, 32);
    return v != before;
}
void info(Ui& u, const char* id, float cx, float cy, const char* t) {
    const Rect r{cx - u.P(10), cy - u.P(10), cx + u.P(10), cy + u.P(10)};
    const Hit h = hit(u, id, r);
    line_icon(u, Icon::kInfo, cx, cy, 14, mix(IM_COL32(0x6A, 0x6A, 0x6A, 255), col::kText, fade(id, h.hovered)));
    if (h.hovered) { u.tip = t; u.tip_at = {r.x0, r.y0, r.x1, r.y1 + u.P(16)}; }  // below the description, not across it
}
void draw_tip(Ui& u) {
    static const char* shown = nullptr;
    static Rect at{};
    if (u.tip) { shown = u.tip; at = u.tip_at; }
    const float t = fade("tooltip", u.tip != nullptr);
    if (t <= 0 || !shown) { shown = nullptr; return; }
    ImDrawList* keep = u.dl;
    u.dl = ImGui::GetForegroundDrawList();
    const float pad = u.P(12), w = std::min(u.P(340), u.size.x - u.P(32));
    const float h = paragraph(u, kRegular, 12, 0, 0, w - 2 * pad, 0, shown, false) + 2 * pad;
    float x = std::clamp(at.cx() - w / 2, u.P(16), u.size.x - u.P(16) - w), y = at.y1 + u.P(6);
    if (y + h > u.size.y - u.P(16)) y = at.y0 - u.P(6) - h;  // no room below: above it
    y = std::max(y, u.P(8));
    auto a = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | (ImU32)std::lround(255 * t) << IM_COL32_A_SHIFT; };
    x = std::round(x);
    box(u, {x, y, x + w, y + h}, 8, a(col::kPopup), a(IM_COL32(0x4A, 0x42, 0x38, 255)));
    paragraph(u, kRegular, 12, x + pad, y + pad, w - 2 * pad, a(IM_COL32(0xD0, 0xD0, 0xD0, 255)), shown);
    u.dl = keep;
}
void progress(Ui& u, Rect r, float t) {
    const float rad = r.h() / 2 / u.s;
    box(u, r, rad, IM_COL32(0xFF, 0xF6, 0xEA, 38));
    t = std::clamp(t, 0.0f, 1.0f);
    if (t > 0) amber_fill(u, {r.x0, r.y0, r.x0 + std::max(r.h(), std::round(r.w() * t)), r.y1}, rad, r.x1);
}
float row(Ui& u, const char* id, Rect card, float y, float ctl_w, const char* name, const char* desc, const char* tip, bool draw) {
    const float pad = u.P(20), x = card.x0 + pad, tw = card.w() - 2 * pad - u.P(ctl_w) - u.P(24);
    const float name_h = u.P(18), v = u.P(14);
    const float dh = desc ? paragraph(u, kRegular, 12, x, 0, tw, 0, desc, false) : 0;
    const float h = v + name_h + (desc ? u.P(2) + dh : 0) + v;
    if (draw) {
        label(u, kMedium, 13, x, y + v + name_h / 2, col::kText, name);
        if (tip) {
            char b[80];
            std::snprintf(b, sizeof b, "%s/i", id);
            info(u, b, x + width(u, kMedium, 13, name) + u.P(16), y + v + name_h / 2, tip);
        }
        if (desc) paragraph(u, kRegular, 12, x, y + v + name_h + u.P(2), tw, col::kDim, desc);
    }
    return h;
}
float page_wheel(Ui&) { return wheel_for(kPage, ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) ? ImGui::GetIO().MouseWheel : 0.0f; }

}  // namespace ui
