// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/settings_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ui {
namespace {

constexpr float kSide = 256, kHead = 88;
const char* const kQuality[4] = {"Low", "Medium", "High", "Ultra"};

struct PageInfo { const char* name; const char* line; Icon icon; };
const PageInfo kPages[7] = {
    {"Overview", "What LumenGrid is doing now, and the settings people change most.", Icon::kHouse},
    {"Lights", "How bright the lights are, and which extra lights you see.", Icon::kLightbulb},
    {"Colour", "From old orange street lamps to modern white ones.", Icon::kPalette},
    {"Performance", "How much is drawn, and how far away.", Icon::kGauge},
    {"Regions", "Where roads are lit, and where LumenGrid stays off.", Icon::kMap},
    {"Night", "What changes near the ground and late at night.", Icon::kMoon},
    {"Presets", "Save your settings, share them, or load someone else's.", Icon::kBookmark},
};

std::string preset_name(const Model& m) { return m.active >= 0 && m.active < (int)m.presets.size() ? m.presets[m.active].name : "Your own settings"; }

std::string short_status(const Model& m) {
    char b[80];
    if (!m.on) return "Lamps are off";
    if (!m.ready) return "Getting ready";
    if (m.areas_done < m.areas) { std::snprintf(b, sizeof b, "%s %d of %d", m.redo ? "Updating" : "Loading", m.areas_done, m.areas); return b; }
    return "All areas loaded";
}

// ---- sidebar ----
void sidebar(Ui& u, View& v, Model& m, Actions& a) {
    const float L = u.P(16), R = u.P(kSide - 16), H = u.size.y;
    lumengrid_icon(u.dl, {u.P(24), u.P(36) - u.P(22) / 2}, u.P(22));
    label(u, kBold, 17, u.P(56), u.P(36), col::kText, "LumenGrid");
    icon_button(u, "more", {R - u.P(32), u.P(20), R, u.P(52)}, Icon::kEllipsis);

    float y = u.P(72);
    for (int i = 0; i < 7; ++i) {
        char id[16];
        std::snprintf(id, sizeof id, "nav%d", i);
        if (nav_item(u, id, {L, y, R, y + u.P(32)}, kPages[i].icon, kPages[i].name, (int)v.page == i)) v.page = (Page)i;
        y += u.P(34);
    }

    // From the bottom up: lamps card, what's new card; the presets get the room in between.
    const Rect lamps{L, H - u.P(16 + 60), R, H - u.P(16)};
    box(u, lamps, 10, col::kCard);
    label(u, kSemiBold, 13, lamps.x0 + u.P(16), lamps.y0 + u.P(21), col::kText, m.on ? "Lamps on" : "Lamps off");
    const std::string st = short_status(m);
    label(u, kRegular, 12, lamps.x0 + u.P(16), lamps.y0 + u.P(41), col::kDim, st.c_str());
    if (toggle(u, "lamps", lamps.x1 - u.P(16), lamps.cy(), m.on)) a.lamps = true;
    float bottom = lamps.y0 - u.P(12);
    if (!m.news_title.empty()) {
        const Rect c{L, bottom - u.P(112), R, bottom};
        box(u, c, 10, col::kCard);
        label(u, kSemiBold, 13, c.x0 + u.P(16), c.y0 + u.P(22), col::kText, m.news_title.c_str());
        label(u, kRegular, 12, c.x0 + u.P(16), c.y0 + u.P(43), col::kDim, m.news_line.c_str());
        const Hit h = hit(u, "news_x", {c.x1 - u.P(36), c.y0 + u.P(8), c.x1 - u.P(8), c.y0 + u.P(36)});
        line_icon(u, Icon::kX, c.x1 - u.P(22), c.y0 + u.P(22), 16, mix(col::kIcon, col::kText, fade("news_x", h.hovered)));
        a.news_dismiss = h.clicked;
        if (button(u, "news_open", {c.x0 + u.P(16), c.y1 - u.P(44), c.x1 - u.P(16), c.y1 - u.P(12)}, m.news_button.c_str())) a.news_open = true;
        bottom = c.y0 - u.P(12);
    }

    y += u.P(24);
    caps(u, u.P(24), y, "Presets");
    y += u.P(16);
    std::vector<int> mine;
    for (int i = 0; i < (int)m.presets.size(); ++i)
        if (m.presets[i].user) mine.push_back(i);
    const float rh = u.P(32);
    const int room = std::max(0, (int)((bottom - y) / rh));
    const bool all = (int)mine.size() <= std::min(room, 5);
    const int n = all ? (int)mine.size() : std::max(0, std::min(room, 6) - 1);
    auto line = [&](const char* id, const char* t, bool on, Icon ic) {
        const Rect r{L, y, R, y + rh};
        const Hit h = hit(u, id, r);
        const float hot = fade(id, h.hovered);
        if (hot > 0) box(u, r, 8, mix(col::kSidebar, h.held ? col::kButton : col::kCard, hot * 0.6f));
        line_icon(u, ic, r.x0 + u.P(21), r.cy(), 14, on ? col::kText : IM_COL32(0x5A, 0x5A, 0x5A, 255));
        u.dl->PushClipRect({r.x0, r.y0}, {r.x1 - u.P(12), r.y1}, true);
        label(u, kMedium, 13, r.x0 + u.P(42), r.cy(), mix(col::kMenuText, col::kText, std::max(on ? 1.0f : 0.0f, hot * 0.7f)), t);
        u.dl->PopClipRect();
        y += rh;
        return h.clicked;
    };
    if (mine.empty() && room > 0) {
        if (line("save_first", "Save your first preset", false, Icon::kPlus)) v.page = Page::kPresets;
    }
    for (int k = 0; k < n; ++k) {
        char id[24];
        std::snprintf(id, sizeof id, "mine%d", k);
        const int i = mine[k];
        if (line(id, m.presets[i].name.c_str(), i == m.active && !m.modified, i == m.active && !m.modified ? Icon::kCheck : Icon::kChevronRight)) a.load_preset = i;
    }
    if (!all && room > 0) {
        char t[40];
        std::snprintf(t, sizeof t, "Show all %d", (int)mine.size());
        if (line("show_all", t, false, Icon::kEllipsis)) v.page = Page::kPresets;
    }
}

// ---- pages: each draws from `y` down and returns where it ends ----
struct Area { float x0, x1; };  // of the cards

void divider(Ui& u, const Rect& c, float y) { u.dl->AddRectFilled({c.x0 + u.P(20), y}, {c.x1 - u.P(20), y + std::max(1.0f, std::floor(u.s))}, IM_COL32(0x32, 0x32, 0x32, 255)); }

struct SliderRow { const char* id; const char* name; const char* desc; const char* tip; int* v; int lo, hi, def; const char* unit; float w = 188; };
constexpr float kValue = 60;
float slider_row(Ui& u, const Rect& c, float y, const SliderRow& r, Actions& a, bool draw = true) {
    const float h = row(u, r.id, c, y, r.w + 16 + kValue, r.name, r.desc, r.tip, draw);
    if (!draw) return h;
    const float x1 = c.x1 - u.P(20), cy = std::round(y + h / 2);
    if (slider(u, r.id, {x1 - u.P(kValue + 16 + r.w), cy - u.P(14), x1 - u.P(kValue + 16), cy + u.P(14)}, *r.v, r.lo, r.hi, r.def)) a.settings = true;
    char b[32];
    if (r.unit) std::snprintf(b, sizeof b, "%d%s", *r.v, r.unit);
    else if (*r.v) std::snprintf(b, sizeof b, "%.2f", *r.v / 100.0);
    else std::snprintf(b, sizeof b, "Off");
    number(u, kMedium, 13, x1, cy, col::kText, b, 1);
    return h;
}

const char* const kTipBright = "How bright the lights are. In X-Plane, brighter lights are also bigger dots. Lower it for smaller, sharper dots; raise it for a stronger city glow.";
const char* const kTipQuality = "How many streets of far-away cities are drawn. Small streets go first, highways last.\nHigh (recommended): every street you could tell apart.\nMedium / Low: fewer far streets, more FPS, for slower PCs.\nUltra: more small streets far away, for strong PCs.";

float overview(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    // What is happening
    const bool loading = m.on && (!m.ready || m.areas_done < m.areas);
    const float notes = (m.guard_fps > 0 ? 1.0f : 0) + (m.dimmed > 0 ? 1.0f : 0);
    Rect c{ar.x0, y, ar.x1, y + u.P(134) + (notes > 0 ? u.P(20) + notes * u.P(24) : 0)};
    box(u, c, 10, col::kCard);
    char b[120];
    if (!m.on) std::snprintf(b, sizeof b, "Lamps are off");
    else if (!m.ready) std::snprintf(b, sizeof b, "Reading the scenery library and airports");
    else if (loading) std::snprintf(b, sizeof b, "%s %d of %d areas", m.redo ? "Updating" : "Loading", m.areas_done, m.areas);
    else std::snprintf(b, sizeof b, "All %d areas loaded", m.areas);
    label(u, kSemiBold, 13, c.x0 + u.P(20), c.y0 + u.P(27), col::kText, b);
    label(u, kRegular, 12, c.x1 - u.P(20), c.y0 + u.P(27), col::kDim,
          !m.on ? "Switch them on at the bottom left" : !m.ready ? "First start: about a minute" : loading ? "Nearest first" : "Up to date", 1);
    progress(u, {c.x0 + u.P(20), c.y0 + u.P(46), c.x1 - u.P(20), c.y0 + u.P(52)}, m.areas > 0 ? (float)m.areas_done / m.areas : 0.0f);
    const float third = (c.w() - u.P(40)) / 3;
    char draw[32], load[32];
    std::snprintf(draw, sizeof draw, "%.0f km", m.draw_km);
    std::snprintf(load, sizeof load, "%.0f km", m.load_km);
    const char* const st[3][2] = {{"Lights shown", m.lights.c_str()}, {"Drawing distance", draw}, {"Loading ahead to", load}};
    for (int i = 0; i < 3; ++i) {
        const float x = c.x0 + u.P(20) + std::round(third * i);
        label(u, kRegular, 12, x, c.y0 + u.P(80), col::kDim, st[i][0]);
        label(u, kSemiBold, 17, x, c.y0 + u.P(106), col::kText, st[i][1]);
    }
    float ny = c.y0 + u.P(134);
    if (notes > 0) divider(u, c, ny);
    ny += u.P(22);
    auto note = [&](ImU32 dot, const char* t) {
        u.dl->AddCircleFilled({c.x0 + u.P(24), std::round(ny)}, u.P(8) / 2, dot, 24);
        label(u, kRegular, 12, c.x0 + u.P(38), ny, col::kMenuText, t);
        ny += u.P(24);
    };
    if (m.guard_fps > 0) { std::snprintf(b, sizeof b, "FPS guard is on: drawing less far to keep your FPS (now %d)", m.guard_fps); note(col::kYellow, b); }
    if (m.dimmed > 0) { std::snprintf(b, sizeof b, "Lights are %d%% dimmer at this altitude", m.dimmed); note(col::kIcon, b); }
    y = c.y1 + u.P(16);

    // The three things people change most
    float ry = y;
    const float ctl = 312;
    const char* d0 = "Every setting in one go.";
    const char* d1 = "How many far streets are drawn.";
    const SliderRow br{"bright", "Brightness", "Lower means smaller, sharper dots.", kTipBright, &m.bright, 25, 200, 80, "%", ctl - 16 - kValue};
    const float hh = row(u, "preset", {ar.x0, 0, ar.x1, 0}, 0, ctl, "", d0, nullptr, false), qh = row(u, "quality", {ar.x0, 0, ar.x1, 0}, 0, ctl, "", d1, nullptr, false);
    const float bh = slider_row(u, {ar.x0, 0, ar.x1, 0}, 0, br, a, false);
    c = {ar.x0, y, ar.x1, y + hh + qh + bh + u.P(8)};
    box(u, c, 10, col::kCard);
    ry += u.P(4);
    row(u, "preset", c, ry, ctl, "Preset", d0, nullptr);
    {
        const float x1 = c.x1 - u.P(20), cy = std::round(ry + hh / 2);
        const Rect r{x1 - u.P(ctl), cy - u.P(18), x1, cy + u.P(18)};
        const Hit h = hit(u, "preset_open", r);
        box(u, r, 8, mix(col::kButton, col::kButtonHot, fade("preset_open", h.hovered)));
        label(u, kMedium, 13, r.x0 + u.P(14), cy, col::kText, preset_name(m).c_str());
        if (m.modified) label(u, kRegular, 12, r.x1 - u.P(36), cy, col::kMenuText, "Modified", 1);
        line_icon(u, Icon::kChevronDown, r.x1 - u.P(20), cy, 16, col::kMenuText);
    }
    ry += hh;
    divider(u, c, ry);
    row(u, "quality", c, ry, ctl, "Quality", d1, kTipQuality);
    { const float x1 = c.x1 - u.P(20), cy = std::round(ry + qh / 2); if (segments(u, "quality", {x1 - u.P(ctl), cy - u.P(18), x1, cy + u.P(18)}, kQuality, 4, m.quality)) a.settings = true; }
    ry += qh;
    divider(u, c, ry);
    slider_row(u, c, ry, br, a);
    y = c.y1 + u.P(16);

    const char* un = "Check for a new version at start";
    const char* ud = "Asks GitHub once. Nothing about you is sent.";
    const char* ut = "When X-Plane starts, LumenGrid asks GitHub once whether a newer version is out, and shows a small notice if there is. Nothing about you or your PC is sent.";
    c = {ar.x0, y, ar.x1, y + row(u, "update", {ar.x0, 0, ar.x1, 0}, 0, 60, un, ud, ut, false)};
    box(u, c, 10, col::kCard);
    row(u, "update", c, y, 60, un, ud, ut);
    if (toggle(u, "update", c.x1 - u.P(20), std::round(c.cy()), m.update_check)) a.update_check = true;
    return c.y1;
}

float rows_card(Ui& u, Area ar, float y, const SliderRow* r, int n, Actions& a) {
    float h = u.P(8);
    for (int i = 0; i < n; ++i) h += slider_row(u, {ar.x0, 0, ar.x1, 0}, 0, r[i], a, false);
    const Rect c{ar.x0, y, ar.x1, y + h};
    box(u, c, 10, col::kCard);
    y += u.P(4);
    for (int i = 0; i < n; ++i) {
        if (i) divider(u, c, y);
        y += slider_row(u, c, y, r[i], a);
    }
    return c.y1;
}

float lights(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    const SliderRow main[] = {
        {"bright", "Brightness / dot size", "Lower means smaller, sharper dots.", kTipBright, &m.bright, 25, 200, 80, "%"},
        {"boost", "Far lights brightness match", "Move it right if far cities look too dark.",
         "Far away, not every small street is drawn, so the ones that are get a bit brighter to make up for it.\nMove it right if far cities look too dark compared to close up; left if they look too bright.", &m.boost, 0, 60, 25, nullptr},
    };
    const SliderRow extra[] = {
        {"traffic", "Highway traffic", "Headlights and taillights on big roads far away.",
         "Car headlights and taillights on big roads far away. Close up, X-Plane draws its own cars.", &m.traffic, 0, 200, 70, "%"},
        {"houses", "House lights", "The warm glow of homes between the streets.", "Light from homes and windows in towns. Adds a warm glow between the streets.", &m.houses, 0, 200, 70, "%"},
        {"extras", "Car parks and junction masts", "Bright lights at malls and motorway junctions.",
         "Bright lights in big car parks (malls, stores) and the tall light poles at motorway junctions.", &m.extras, 0, 200, 100, "%"},
    };
    y = rows_card(u, ar, y, main, 2, a);
    y += u.P(32);
    caps(u, ar.x0 + u.P(4), y, "Extra lights");
    y += u.P(16);
    return rows_card(u, ar, y, extra, 3, a);
}

float coming(Ui& u, Area ar, float y) {
    const Rect c{ar.x0, y, ar.x1, y + u.P(64)};
    box(u, c, 10, col::kCard);
    label(u, kRegular, 12, c.x0 + u.P(20), c.cy(), col::kDim, "This page comes in the next step.");
    return c.y1;
}

void toast(Ui& u, const Model& m) {
    static Model::Applying shown = Model::kIdle;
    if (m.applying != Model::kIdle) shown = m.applying;
    const float t = fade("toast", m.applying != Model::kIdle);
    if (t <= 0) return;
    ImDrawList* keep = u.dl;
    u.dl = ImGui::GetForegroundDrawList();
    const char* s = shown == Model::kApplying ? "Applying..." : "Applied";
    auto a = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | (ImU32)std::lround(255 * t) << IM_COL32_A_SHIFT; };
    const float w = u.P(44) + width(u, kMedium, 13, s) + u.P(16), x1 = u.size.x - u.P(24), y1 = u.size.y - u.P(20) + u.P(6) * (1 - t);
    const Rect r{std::round(x1 - w), std::round(y1 - u.P(40)), x1, std::round(y1)};
    box(u, r, 10, a(col::kButton), a(IM_COL32(0x44, 0x44, 0x44, 255)));
    const ImVec2 c{r.x0 + u.P(24), r.cy()};
    if (shown == Model::kApplying) {
        const float t0 = (float)std::fmod(ImGui::GetTime() * 5.0, 6.2831853);
        u.dl->PathArcTo(c, u.P(12) / 2, t0, t0 + 4.4f, 24);
        u.dl->PathStroke(a(col::kText), std::max(1.0f, 1.6f * u.s));
    } else line_icon(u, Icon::kCheck, c.x, c.y, 16, a(col::kGreen));
    label(u, kMedium, 13, r.x0 + u.P(44), r.cy(), a(col::kText), s);
    u.dl = keep;
}

}  // namespace

Actions draw_settings(Ui& u, View& v, Model& m) {
    Actions a;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(u.size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
    ImGui::Begin("settings", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    u.dl = ImGui::GetWindowDrawList();
    u.tip = nullptr;
    const float side = u.P(kSide), W = u.size.x, H = u.size.y;
    u.dl->AddRectFilled({0, 0}, {side, H}, col::kSidebar, u.P(12), ImDrawFlags_RoundTopLeft | ImDrawFlags_RoundBottomLeft);
    u.dl->AddRectFilled({side, 0}, {W, H}, col::kMain, u.P(12), ImDrawFlags_RoundTopRight | ImDrawFlags_RoundBottomRight);

    // The top strip moves the window; the buttons on it come after, so they win.
    ImGui::SetNextItemAllowOverlap();
    const Hit top = hit(u, "drag", {0, 0, W, u.P(64)});
    a.drag_start = ImGui::IsItemActivated();
    a.dragging = top.held;
    if (icon_button(u, "close", {W - u.P(48), u.P(20), W - u.P(16), u.P(52)}, Icon::kX)) a.close = true;
    sidebar(u, v, m, a);

    const int p = (int)v.page;
    label(u, kBold, 20, side + u.P(32), u.P(36), col::kText, kPages[p].name);
    label(u, kRegular, 12, side + u.P(32), u.P(61), col::kDim, kPages[p].line);

    // The page, scrolled by hand: smooth, with a slim bar.
    ImGui::SetCursorScreenPos({side, u.P(kHead)});
    ImGui::BeginChild("page", {W - side, H - u.P(kHead) - u.P(1)}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav);
    ImDrawList* outer = u.dl;
    u.dl = ImGui::GetWindowDrawList();
    const Area ar{side + u.P(32), W - u.P(32)};
    const float y0 = u.P(kHead) - std::round(v.scroll[p]);
    float end = y0;
    switch (v.page) {
        case Page::kOverview: end = overview(u, v, m, a, ar, y0); break;
        case Page::kLights: end = lights(u, v, m, a, ar, y0); break;
        default: end = coming(u, ar, y0); break;
    }
    const float view_h = H - u.P(kHead), full = end - y0 + u.P(32), most = std::max(0.0f, full - view_h);
    v.scroll_to[p] = std::clamp(v.scroll_to[p] - page_wheel(u) * u.P(64), 0.0f, most);
    if (most > 0) {
        const float bh = std::max(u.P(32), view_h * view_h / full - u.P(16)), room = view_h - u.P(16) - bh;
        const float by = u.P(kHead) + u.P(4) + room * (v.scroll[p] / most);
        const Hit h = hit(u, "bar", {W - u.P(16), u.P(kHead), W - u.P(2), H - u.P(12)});
        static float grab = 0;
        if (h.held) {
            if (ImGui::IsItemActivated()) grab = ImGui::GetIO().MousePos.y >= by && ImGui::GetIO().MousePos.y <= by + bh ? ImGui::GetIO().MousePos.y - by : bh / 2;
            v.scroll_to[p] = v.scroll[p] = std::clamp((ImGui::GetIO().MousePos.y - grab - u.P(kHead) - u.P(4)) / std::max(1.0f, room), 0.0f, 1.0f) * most;
        }
        const float hot = fade("bar", h.hovered || h.held);
        box(u, {W - u.P(11) - u.P(1) * hot, by, W - u.P(6), by + bh}, 3, mix(col::kButton, IM_COL32(0x56, 0x56, 0x56, 255), hot));
    }
    v.scroll[p] += (v.scroll_to[p] - v.scroll[p]) * std::min(1.0f, ImGui::GetIO().DeltaTime * 18);
    if (std::fabs(v.scroll_to[p] - v.scroll[p]) < 0.5f) v.scroll[p] = v.scroll_to[p];
    ImGui::EndChild();
    u.dl = outer;
    if (v.scroll[p] > 0.5f) u.dl->AddRectFilled({side, u.P(kHead) - 1}, {W, u.P(kHead)}, col::kBorder);
    toast(u, m);
    draw_tip(u);
    ImGui::End();
    ImGui::PopStyleVar(3);
    return a;
}

}  // namespace ui
