// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/settings_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstdlib>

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
    title(u, 17, u.P(56), u.P(36), "LumenGrid");
    const Rect more{R - u.P(32), u.P(20), R, u.P(52)};
    if (icon_button(u, "more", more, Icon::kEllipsis)) open_popup("more_menu");
    {
        const PopupItem items[] = {{"About LumenGrid", Icon::kInfo, false, nullptr}, {"Make bug report", Icon::kBug, false, nullptr},
                                   {"Reload settings file", Icon::kRefreshCw, false, nullptr}, {m.update_item.c_str(), Icon::kDownload, false, nullptr},
                                   {m.popped_out ? "Put back into X-Plane" : "Open in its own window", Icon::kExternalLink, false, nullptr}};
        switch (popup(u, "more_menu", more, 236, items, m.can_pop_out ? 5 : 4, false)) {
            case 0: a.about = true; break;
            case 1: a.report = true; break;
            case 2: a.reload = true; break;
            case 3: a.update_now = true; break;
            case 4: a.pop_out = true; break;
        }
    }

    float y = u.P(72);
    for (int i = 0; i < 7; ++i) {
        char id[16];
        std::snprintf(id, sizeof id, "nav%d", i);
        if (nav_item(u, id, {L, y, R, y + u.P(32)}, kPages[i].icon, kPages[i].name, (int)v.page == i)) v.page = (Page)i;
        y += u.P(34);
    }

    // From the bottom up: lamps card, what's new card; the presets get the room in between.
    const Rect lamps{L, H - u.P(16 + 60), R, H - u.P(16)};
    card(u, lamps);
    label(u, kSemiBold, 13, lamps.x0 + u.P(16), lamps.y0 + u.P(21), col::kText, m.on ? "Lamps on" : "Lamps off");
    const std::string st = short_status(m);
    label(u, kRegular, 12, lamps.x0 + u.P(16), lamps.y0 + u.P(41), col::kDim, st.c_str());
    if (toggle(u, "lamps", lamps.x1 - u.P(16), lamps.cy(), m.on)) a.lamps = true;
    float bottom = lamps.y0 - u.P(12);
    if (!m.news_title.empty() && bottom - u.P(124) >= y) {  // not in a very low window
        const Rect c{L, bottom - u.P(112), R, bottom};
        card(u, c);
        label(u, kSemiBold, 13, c.x0 + u.P(16), c.y0 + u.P(22), col::kText, m.news_title.c_str());
        label(u, kRegular, 12, c.x0 + u.P(16), c.y0 + u.P(43), col::kDim, m.news_line.c_str());
        const Hit h = hit(u, "news_x", {c.x1 - u.P(36), c.y0 + u.P(8), c.x1 - u.P(8), c.y0 + u.P(36)});
        line_icon(u, Icon::kX, c.x1 - u.P(22), c.y0 + u.P(22), 16, mix(col::kIcon, col::kText, fade("news_x", h.hovered)));
        a.news_dismiss = h.clicked;
        if (button(u, "news_open", {c.x0 + u.P(16), c.y1 - u.P(44), c.x1 - u.P(16), c.y1 - u.P(12)}, m.news_button.c_str())) a.news_open = true;
        bottom = c.y0 - u.P(12);
    }

    y += u.P(24);
    if (bottom - y < u.P(48)) return;  // no room for even one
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
        if (hot > 0) glass(u, r, 8, mix(col::kNoGlass, h.held ? col::kGlassHot : col::kGlassButton, hot * 0.7f));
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

void divider(Ui& u, const Rect& c, float y) { glass(u, {c.x0 + u.P(20), y, c.x1 - u.P(20), y + std::max(1.0f, std::floor(u.s))}, 0, IM_COL32(0xFF, 0xF0, 0xE0, 14)); }

using Show = std::string (*)(int v);
std::string percent(int v) { return std::to_string(v) + "%"; }
std::string hundredths(int v) { char b[16]; std::snprintf(b, sizeof b, "%.2f", v / 100.0); return v ? b : "Off"; }
std::string kilometres(int v) { return v >= kKmMax ? "Horizon" : std::to_string(v) + " km"; }
std::string frames(int v) { return v < 15 ? "Off" : std::to_string(v) + " FPS"; }
std::string dimmer(int v) { return v ? "-" + std::to_string(v) + "%" : "Off"; }
std::string lamp_mix(int v) { return v == 100 ? "Real mix" : v < 100 ? "Orange " + std::to_string(100 - v) + "%" : "White " + std::to_string(v - 100) + "%"; }

struct SliderRow { const char* id; const char* name; const char* desc; const char* tip; int* v; int lo, hi, def; Show show; bool Actions::*done = &Actions::settings; float w = 188; };
constexpr float kValue = 60;
// A value typed by hand: "80", "80 %", "0,25" (hundredths), "off", "horizon". False if it is no number.
bool read_typed(const std::string& t, const SliderRow& r, int& v) {
    std::string s;
    for (char c : t) s += c == ',' ? '.' : (char)std::tolower((unsigned char)c);
    if (s.find("off") != std::string::npos) { v = r.lo; return true; }
    if (s.find("hor") != std::string::npos) { v = r.hi; return true; }
    const char* p = s.c_str();
    while (*p == ' ') ++p;
    char* e = nullptr;
    double d = std::strtod(p, &e);
    if (e == p || !std::isfinite(d)) return false;
    if (r.show == hundredths && s.find('.') != std::string::npos) d *= 100;
    if (r.show == dimmer) d = std::fabs(d);
    v = (int)std::lround(std::clamp(d, (double)r.lo, (double)r.hi));
    return true;
}
std::string to_type(const SliderRow& r) {  // what the box starts with
    char b[16];
    if (r.show == hundredths) { std::snprintf(b, sizeof b, "%.2f", *r.v / 100.0); return b; }
    if (r.show == frames && *r.v < 15) return "0";
    return std::to_string(*r.v);
}
void value_box(Ui& u, const SliderRow& r, float x1, float cy, float w, Actions& a) {
    char id[48];
    std::snprintf(id, sizeof id, "%s/value", r.id);
    std::string typed;
    int v = *r.v;
    if (typed_value(u, id, x1, cy, w, r.show(*r.v).c_str(), to_type(r).c_str(), typed) && read_typed(typed, r, v) && v != *r.v) { *r.v = v; a.*r.done = true; }
}
float slider_row(Ui& u, const Rect& c, float y, const SliderRow& r, Actions& a, bool draw = true) {
    const float h = row(u, r.id, c, y, r.w + 16 + kValue, r.name, r.desc, r.tip, draw);
    if (!draw) return h;
    const float x1 = c.x1 - u.P(20), cy = std::round(y + h / 2);
    if (slider(u, r.id, {x1 - u.P(kValue + 16 + r.w), cy - u.P(14), x1 - u.P(kValue + 16), cy + u.P(14)}, *r.v, r.lo, r.hi, r.def)) a.*r.done = true;
    value_box(u, r, x1, cy, kValue, a);
    return h;
}

const char* const kTipBright = "How bright the lights are. In X-Plane, brighter lights are also bigger dots. Lower it for smaller, sharper dots; raise it for a stronger city glow.";
const char* const kTipQuality = "How many streets of far-away cities are drawn. Small streets go first, highways last.\nHigh (recommended): every street you could tell apart.\nMedium / Low: fewer far streets, more FPS, for slower PCs.\nUltra: more small streets far away, for strong PCs.";

float overview(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    // What is happening
    const bool loading = m.on && (!m.ready || m.areas_done < m.areas);
    const float notes = (m.guard_fps > 0 ? 1.0f : 0) + (m.dimmed > 0 ? 1.0f : 0);
    Rect c{ar.x0, y, ar.x1, y + u.P(134) + (notes > 0 ? u.P(20) + notes * u.P(24) : 0)};
    card(u, c);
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
    const SliderRow br{"bright", "Brightness", "Lower means smaller, sharper dots.", kTipBright, &m.bright, 25, 200, 80, percent, &Actions::settings, ctl - 16 - kValue};
    const float hh = row(u, "preset", {ar.x0, 0, ar.x1, 0}, 0, ctl, "", d0, nullptr, false), qh = row(u, "quality", {ar.x0, 0, ar.x1, 0}, 0, ctl, "", d1, nullptr, false);
    const float bh = slider_row(u, {ar.x0, 0, ar.x1, 0}, 0, br, a, false);
    c = {ar.x0, y, ar.x1, y + hh + qh + bh + u.P(8)};
    card(u, c);
    ry += u.P(4);
    row(u, "preset", c, ry, ctl, "Preset", d0, nullptr);
    {
        const float x1 = c.x1 - u.P(20), cy = std::round(ry + hh / 2);
        const Rect r{x1 - u.P(ctl), cy - u.P(18), x1, cy + u.P(18)};
        const Hit h = hit(u, "preset_open", r);
        if (h.clicked) open_popup("preset_menu");
        glass(u, r, 8, mix(col::kGlassButton, col::kGlassHot, fade("preset_open", h.hovered)));
        label(u, kMedium, 13, r.x0 + u.P(14), cy, col::kText, preset_name(m).c_str());
        if (m.modified) label(u, kRegular, 12, r.x1 - u.P(36), cy, col::kMenuText, "Modified", 1);
        line_icon(u, Icon::kChevronDown, r.x1 - u.P(20), cy, 16, col::kMenuText);
        std::vector<PopupItem> items;
        for (int i = 0; i < (int)m.presets.size(); ++i) items.push_back({m.presets[i].name.c_str(), Icon::kCount, i == m.active && !m.modified, m.presets[i].user ? "Yours" : nullptr});
        const int pick = popup(u, "preset_menu", r, ctl, items.data(), (int)items.size(), true);
        if (pick >= 0) a.load_preset = pick;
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
    card(u, c);
    row(u, "update", c, y, 60, un, ud, ut);
    if (toggle(u, "update", c.x1 - u.P(20), std::round(c.cy()), m.update_check)) a.update_check = true;
    return c.y1;
}

float rows_card(Ui& u, Area ar, float y, const SliderRow* r, int n, Actions& a) {
    float h = u.P(8);
    for (int i = 0; i < n; ++i) h += slider_row(u, {ar.x0, 0, ar.x1, 0}, 0, r[i], a, false);
    const Rect c{ar.x0, y, ar.x1, y + h};
    card(u, c);
    y += u.P(4);
    for (int i = 0; i < n; ++i) {
        if (i) divider(u, c, y);
        y += slider_row(u, c, y, r[i], a);
    }
    return c.y1;
}

float lights(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    const SliderRow main[] = {
        {"bright", "Brightness / dot size", "Lower means smaller, sharper dots.", kTipBright, &m.bright, 25, 200, 80, percent},
        {"boost", "Far lights brightness match", "Move it right if far cities look too dark.",
         "Far away, not every small street is drawn, so the ones that are get a bit brighter to make up for it.\nMove it right if far cities look too dark compared to close up; left if they look too bright.", &m.boost, 0, 60, 25, hundredths},
    };
    const SliderRow extra[] = {
        {"traffic", "Highway traffic", "Headlights and taillights on big roads far away.",
         "Car headlights and taillights on big roads far away. Close up, X-Plane draws its own cars.", &m.traffic, 0, 200, 70, percent},
        {"houses", "House lights", "The warm glow of homes between the streets.", "Light from homes and windows in towns. Adds a warm glow between the streets.", &m.houses, 0, 200, 70, percent},
        {"extras", "Car parks and junction masts", "Bright lights at malls and motorway junctions.",
         "Bright lights in big car parks (malls, stores) and the tall light poles at motorway junctions.", &m.extras, 0, 200, 100, percent},
    };
    y = rows_card(u, ar, y, main, 2, a);
    y += u.P(32);
    caps(u, ar.x0 + u.P(4), y, "Extra lights");
    y += u.P(16);
    return rows_card(u, ar, y, extra, 3, a);
}

// Sodium, warm white and LED lamps as they look on a screen, and the lamp colour setting on top: the same mix as
// spike::shift_color, towards all sodium or all LED.
constexpr float kLampRgb[3][3] = {{1.0f, 0.62f, 0.24f}, {1.0f, 0.80f, 0.55f}, {1.0f, 0.93f, 0.83f}};
ImU32 lamp(int kind, int color, float alpha = 1) {
    const float* q = kLampRgb[kind];
    const float* to = kLampRgb[color < 100 ? 0 : 2];
    const float k = std::abs(color - 100) / 100.0f;
    auto c = [&](int i) { return (int)std::lround((q[i] + (to[i] - q[i]) * k) * 255); };
    return IM_COL32(c(0), c(1), c(2), (int)(alpha * 255));
}

float colour(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    const char* tip = "Middle: the real mix of old orange sodium and white LED lamps for each country.\nLeft: more orange, like cities 15 years ago.\nRight: more white LED, like modern cities.";
    Rect c{ar.x0, y, ar.x1, y + u.P(150)};
    card(u, c);
    const SliderRow r{"color", "Lamp colour", "Only street lamps change. Cars and houses keep their own colours.", tip, &m.color, 0, 200, 100, lamp_mix};
    const float h = row(u, r.id, c, y + u.P(4), 110, r.name, r.desc, r.tip);
    value_box(u, r, c.x1 - u.P(20), y + u.P(4) + std::round(h / 2), 100, a);
    const float x0 = c.x0 + u.P(20), x1 = c.x1 - u.P(20), cy = c.y0 + u.P(92);
    const int before = m.color;
    const ImU32 left = lamp(0, 100), right = lamp(2, 100);
    if (colour_slider(u, "color", {x0, cy - u.P(14), x1, cy + u.P(14)}, m.color, 0, 200, 100, left, mix(left, right, 0.5f), right)) {
        if (std::abs(m.color - 100) < 3 && ImGui::GetIO().MouseWheel == 0) m.color = 100;  // snaps to the real mix in the middle
        if (m.color != before) a.settings = true;
    }
    const float ly = cy + u.P(30);
    label(u, kRegular, 12, x0, ly, col::kDim, "All orange");
    label(u, kRegular, 12, (x0 + x1) / 2, ly, col::kDim, "Real mix", 0.5f);
    label(u, kRegular, 12, x1, ly, col::kDim, "All white", 1);
    y = c.y1 + u.P(32);

    // A few streets from above, in the lamps' true colours.
    caps(u, ar.x0 + u.P(4), y, "Example town");
    y += u.P(16);
    c = {ar.x0, y, ar.x1, y + u.P(190)};
    box(u, c, 10, IM_COL32(0x0B, 0x0B, 0x0D, 255));
    u.dl->PushClipRect({c.x0, c.y0}, {c.x1, c.y1}, true);
    unsigned seed = 77;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (seed >> 16 & 1023) / 1023.0f; };
    const float s = u.s;
    auto street = [&](float ax, float ay, float bx, float by, float step, float size, int main) {
        const float len = std::hypot(bx - ax, by - ay);
        const int kind = main ? 2 : rnd() < 0.55f ? 0 : rnd() < 0.5f ? 1 : 2;  // a street has one sort of lamp
        for (float d = step * rnd(); d < len; d += step) {
            const float px = c.x0 + (ax + (bx - ax) * d / len) * s, py = c.y0 + (ay + (by - ay) * d / len) * s;
            u.dl->AddCircleFilled({px, py}, (size + 2.6f) * s, lamp(kind, m.color, u.fonts->linear ? 0.03f : 0.13f), 10);
            u.dl->AddCircleFilled({px, py}, size * s, lamp(kind, m.color, 0.95f), 8);
        }
    };
    const float W = c.w() / s;
    street(-10, 150, W + 10, 62, 13, 1.9f, 1);
    street(W * 0.36f, -10, W * 0.47f, 200, 13, 1.7f, 0);
    for (int i = 0; i < 9; ++i) {  // side streets, following the main road
        const float t = 0.06f + 0.105f * i, x = W * t, yy = 150 - 88 * t;
        street(x, yy - 12, x - 16, yy - 58 - 24 * rnd(), 10, 1.15f, 0);
        street(x + 14, yy + 12, x + 26, yy + 44 + 26 * rnd(), 10, 1.15f, 0);
    }
    for (int i = 0; i < 3; ++i) street(W * 0.08f, 100 - 22.0f * i, W * 0.92f, 26 - 22.0f * i, 11, 1.1f, 0);
    street(W * 0.10f, 178, W * 0.90f, 104, 11, 1.1f, 0);
    street(W * 0.30f, 186, W * 0.96f, 126, 11, 1.1f, 0);
    u.dl->PopClipRect();
    u.dl->AddRect({c.x0, c.y0}, {c.x1, c.y1}, IM_COL32(0x20, 0x1E, 0x1D, 255), u.P(10), std::max(1.0f, std::floor(u.s)));
    return c.y1;
}

struct ChoiceRow { const char* id; const char* name; const char* desc; const char* tip; const char* const* names; int n; int* sel; };
float choice_row(Ui& u, const Rect& c, float y, const ChoiceRow& r, float ctl, Actions& a, bool draw = true) {
    const float h = row(u, r.id, c, y, ctl, r.name, r.desc, r.tip, draw);
    if (!draw) return h;
    const float x1 = c.x1 - u.P(20), cy = std::round(y + h / 2);
    if (segments(u, r.id, {x1 - u.P(ctl), cy - u.P(18), x1, cy + u.P(18)}, r.names, r.n, *r.sel)) a.settings = true;
    return h;
}

float performance(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    const ChoiceRow q{"quality", "Quality", "How many far streets are drawn.", kTipQuality, kQuality, 4, &m.quality};
    const SliderRow range{"range", "Distance", "How far away lights are drawn.",
                          "How far away LumenGrid draws lights. All the way right goes to the horizon (up to 300 km). Lower it if your FPS drops when flying high.", &m.range_km, kKmMin, kKmMax, kKmMax, kilometres, &Actions::range};
    const float qh = choice_row(u, {ar.x0, 0, ar.x1, 0}, 0, q, 312, a, false), rh = slider_row(u, {ar.x0, 0, ar.x1, 0}, 0, range, a, false);
    const Rect c{ar.x0, y, ar.x1, y + qh + rh + u.P(8)};
    card(u, c);
    y += u.P(4);
    choice_row(u, c, y, q, 312, a);
    divider(u, c, y + qh);
    slider_row(u, c, y + qh, range, a);
    y = c.y1 + u.P(32);
    caps(u, ar.x0 + u.P(4), y, "Automatic");
    y += u.P(16);
    const SliderRow autos[] = {
        {"fps", "FPS guard", "Draws less far when your FPS drops below this.",
         "Pick the lowest FPS you are OK with. If you drop below it, LumenGrid draws less far (down to 40 km), then slowly further again while your FPS holds. Good for VR.", &m.fps, kFpsMin, kFpsMax, kFpsMin, frames, &Actions::fps},
        {"altdim", "Dimmer at high altitude", "Softer lights as you climb.",
         "Makes lights softer as you climb (steps at 2,000, 4,500 and 7,000 m), so cities do not look like a glowing carpet from cruise. Never on the ground, also at high airports. 0 = off.", &m.alt_dim, 0, 70, 0, dimmer},
    };
    return rows_card(u, ar, y, autos, 2, a);
}

float regions(Ui& u, View& v, Model& m, Actions& a, Area ar, float y) {
    static const char* const kThree[3] = {"Auto", "Lit", "Dark"};
    const ChoiceRow rows[2] = {
        {"motorway", "Motorways between towns", "Auto follows what is usual in each country.",
         "Street lights along motorways outside towns.\nAuto: dark in Europe, the USA and Canada (motorways there have no lights between towns, only at junctions), lit elsewhere.\nLit / Dark: the same everywhere. Lights in and near towns stay either way.", kThree, 3, &m.motorway},
        {"country", "Roads between towns", "Villages keep their lights either way.",
         "Street lights on country roads between towns.\nAuto: dark where that is the custom (Europe, the USA, Canada), lit elsewhere.\nLit / Dark: the same everywhere. Villages keep their lights either way.", kThree, 3, &m.country}};
    const float h0 = choice_row(u, {ar.x0, 0, ar.x1, 0}, 0, rows[0], 246, a, false), h1 = choice_row(u, {ar.x0, 0, ar.x1, 0}, 0, rows[1], 246, a, false);
    Rect c{ar.x0, y, ar.x1, y + h0 + h1 + u.P(8)};
    card(u, c);
    y += u.P(4);
    choice_row(u, c, y, rows[0], 246, a);
    divider(u, c, y + h0);
    choice_row(u, c, y + h0, rows[1], 246, a);
    y = c.y1 + u.P(16);

    // Airports without LumenGrid lights: a box to add one, then a tag for each.
    const char* desc = "For airports whose scenery already has its own street lights.";
    const float x0 = ar.x0 + u.P(20), x1 = ar.x1 - u.P(20), th = u.P(32), gap = u.P(8);
    int missing = 0;
    auto tags = [&](float ty, bool draw) {  // returns the height
        float x = x0, yy = ty;
        for (int i = 0; i < (int)m.airports.size(); ++i) {
            const Model::Airport& p = m.airports[i];
            char km[24];
            std::snprintf(km, sizeof km, "%g km", std::round(p.km * 10) / 10);
            const float cw = width(u, kSemiBold, 13, p.code.c_str()), kw = width(u, kRegular, 12, km), dot = p.found == 0 ? u.P(16) : 0;
            const float w = u.P(12) + dot + cw + gap + kw + u.P(32);
            if (x > x0 && x + w > x1) { x = x0; yy += th + gap; }
            if (draw) {
                const Rect r{x, yy, x + w, yy + th};
                glass(u, r, 8, col::kGlassButton);
                if (dot > 0) u.dl->AddCircleFilled({x + u.P(16), r.cy()}, u.P(8) / 2, col::kRed, 24);
                label(u, kSemiBold, 13, x + u.P(12) + dot, r.cy(), col::kText, p.code.c_str());
                label(u, kRegular, 12, x + u.P(12) + dot + cw + gap, r.cy(), col::kDim, km);
                char id[32];
                std::snprintf(id, sizeof id, "tag%d", i);
                if (icon_button(u, id, {r.x1 - u.P(30), yy + u.P(2), r.x1 - u.P(2), r.y1 - u.P(2)}, Icon::kX, 14)) a.remove_airport = i;
            }
            x += w + gap;
        }
        return m.airports.empty() ? 0.0f : yy + th - ty;
    };
    std::string note = m.airport_error;
    for (const auto& p : m.airports)
        if (p.found == 0) { ++missing; if (m.airport_error.empty()) note += (note.empty() ? "" : ", ") + p.code; }
    if (m.airport_error.empty() && missing) note += missing > 1 ? " were not found in your scenery." : " was not found in your scenery.";
    const float hh = row(u, "airports", {ar.x0, 0, ar.x1, 0}, 0, 0, "", desc, nullptr, false), tagh = tags(0, false);
    const float noteh = note.empty() ? 0 : u.P(28), eh = u.P(36);
    c = {ar.x0, y, ar.x1, y + hh + u.P(4) + eh + noteh + (tagh > 0 ? u.P(16) + tagh : 0) + u.P(20)};
    card(u, c);
    row(u, "airports", c, y + u.P(2), 0, "No LumenGrid lights near", desc,
        "Type an airport's code (for example EGLL) and how far around it LumenGrid should stay off, from 1 to 50 km, then press Add. The lights there are placed again, which takes a little while.");
    y += hh + u.P(4);
    const float bw = u.P(88), kw = u.P(72);
    const Rect kmr{x1 - bw - gap - u.P(32) - kw, y, x1 - bw - gap - u.P(32), y + eh};
    bool add = edit(u, "airport", {x0, y, kmr.x0 - gap, y + eh}, v.airport, "Airport code, like EGLL", 60, !m.airport_error.empty());
    add |= edit(u, "airport_km", kmr, v.airport_km, "5", 4);
    label(u, kRegular, 12, kmr.x1 + gap, kmr.cy(), col::kDim, "km");
    add |= button(u, "airport_add", {x1 - bw, y, x1, y + eh}, "Add", !v.airport.empty(), Icon::kPlus);
    if (add && !v.airport.empty()) {
        std::string k = v.airport_km;
        std::replace(k.begin(), k.end(), ',', '.');
        const double d = std::atof(k.c_str());
        a.add_airports = v.airport;
        a.add_km = d > 0 ? (float)std::clamp(d, 1.0, 50.0) : 5.0f;
    }
    y += eh;
    if (!note.empty()) { label(u, kRegular, 12, x0, y + u.P(18), col::kRed, note.c_str()); y += noteh; }
    if (tagh > 0) tags(y + u.P(16), true);
    return c.y1;
}

float night(Ui& u, View&, Model& m, Actions& a, Area ar, float y) {
    const char* n[2] = {"Fade near the ground", "Late night dimming"};
    const char* d[2] = {"Below 1,500 ft, so runway lights stand out.", "Some streets go dark or dim from 00:30 to 05:00, where towns really do that."};
    const char* t[2] = {"Below 1,500 ft, LumenGrid's lights get thinner, so runway and approach lights stand out on final. Off: the city stays full all the way down.",
                        "Between 00:30 and 05:00 local time, some streets go dark or dimmer, where towns really do that to save energy (for example France, the UK and Germany). Switch it off to keep every lamp on all night."};
    const float h0 = row(u, "fade", {ar.x0, 0, ar.x1, 0}, 0, 60, n[0], d[0], t[0], false), h1 = row(u, "late", {ar.x0, 0, ar.x1, 0}, 0, 60, n[1], d[1], t[1], false);
    const Rect c{ar.x0, y, ar.x1, y + h0 + h1 + u.P(8)};
    card(u, c);
    y += u.P(4);
    row(u, "fade", c, y, 60, n[0], d[0], t[0]);
    if (toggle(u, "fade", c.x1 - u.P(20), std::round(y + h0 / 2), m.fade)) a.fade = true;
    y += h0;
    divider(u, c, y);
    row(u, "late", c, y, 60, n[1], d[1], t[1]);
    if (toggle(u, "late", c.x1 - u.P(20), std::round(y + h1 / 2), m.late_night)) a.late_night = true;
    return c.y1;
}

float presets(Ui& u, View& v, Model& m, Actions& a, Area ar, float y) {
    const float pad = u.P(20), gap = u.P(8);
    // Save and share
    const char* d = "Keeps every setting except the FPS guard and your airports.";
    const float h = row(u, "save", {ar.x0, 0, ar.x1, 0}, 0, 0, "", d, nullptr, false);
    Rect c{ar.x0, y, ar.x1, y + h + u.P(36) + u.P(12) + u.P(36) + u.P(20)};
    card(u, c);
    row(u, "save", c, y + u.P(2), 0, "Save current settings", d, "Saves a small text file in LumenGrid's presets folder. Send that file to share it, or use Copy and Paste.");
    y += h;
    const float x0 = c.x0 + pad, x1 = c.x1 - pad, bw = u.P(96);
    bool save = edit(u, "save_name", {x0, y, x1 - bw - gap, y + u.P(36)}, v.save_name, "Name of the preset", 40);
    save |= button(u, "save", {x1 - bw, y, x1, y + u.P(36)}, "Save", !v.save_name.empty(), Icon::kSave);
    if (save && !v.save_name.empty()) a.save_as = v.save_name;
    y += u.P(48);
    const char* const names[4] = {"Copy to share", "Paste", "Open folder", "Rescan"};
    const Icon icons[4] = {Icon::kCopy, Icon::kClipboardPaste, Icon::kFolderOpen, Icon::kRefreshCw};
    bool Actions::*const does[4] = {&Actions::copy, &Actions::paste, &Actions::open_folder, &Actions::rescan};
    float need = 0, tw[4];
    for (int i = 0; i < 4; ++i) need += tw[i] = width(u, kSemiBold, 13, names[i]) + u.P(24);
    const float more = std::max(0.0f, (x1 - x0 - 3 * gap - need) / 4);  // the same air in each
    float bx = x0;
    for (int i = 0; i < 4; ++i) {
        const float e = i == 3 ? x1 : std::round(bx + tw[i] + more);
        char id[16];
        std::snprintf(id, sizeof id, "share%d", i);
        if (button(u, id, {bx, y, e, y + u.P(36)}, names[i], true, icons[i])) a.*does[i] = true;
        bx = e + gap;
    }
    y = c.y1;

    for (int part = 0; part < 2; ++part) {  // yours, then built in
        std::vector<int> list;
        for (int i = 0; i < (int)m.presets.size(); ++i)
            if (m.presets[i].user == (part == 0)) list.push_back(i);
        y += u.P(32);
        caps(u, ar.x0 + u.P(4), y, part ? "Built in" : "Yours");
        y += u.P(16);
        const float rh = u.P(48);
        c = {ar.x0, y, ar.x1, y + std::max<size_t>(1, list.size()) * rh + u.P(8)};
        card(u, c);
        y += u.P(4);
        if (list.empty()) label(u, kRegular, 12, x0, std::round(y + rh / 2), col::kDim, "None yet. Save one above, or put shared preset files in the folder and press Rescan.");
        for (size_t k = 0; k < list.size(); ++k, y += rh) {
            const int i = list[k];
            const bool on = i == m.active;
            const float cy = std::round(y + rh / 2);
            if (k) divider(u, c, y);
            char id[32];
            std::snprintf(id, sizeof id, "load%d", i);
            const Rect b{x1 - u.P(72), cy - u.P(15), x1, cy + u.P(15)};
            if (on) line_icon(u, Icon::kCheck, x0 + u.P(8), cy, 16, col::kText);
            label(u, on ? kSemiBold : kMedium, 13, on ? x0 + u.P(28) : x0, cy, on ? col::kText : IM_COL32(0xDC, 0xD8, 0xD2, 255), m.presets[i].name.c_str());
            if (on) label(u, kRegular, 12, m.modified ? b.x0 - u.P(12) : x1, cy, col::kMenuText, m.modified ? "Modified" : "Active", 1);
            if (!on || m.modified) if (button(u, id, b, "Load")) a.load_preset = i;
        }
        y = c.y1;
    }
    return y;
}

void toast(Ui& u, const Model& m) {
    static Model::Note shown = Model::kNone;
    static std::string words;
    if (m.note != Model::kNone) { shown = m.note; words = m.note_text; }
    const float t = fade("toast", m.note != Model::kNone);
    if (t <= 0) return;
    ImDrawList* keep = u.dl;
    u.dl = ImGui::GetForegroundDrawList();
    const char* s = words.c_str();
    auto a = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | (ImU32)std::lround(255 * t) << IM_COL32_A_SHIFT; };
    const float w = u.P(44) + width(u, kMedium, 13, s) + u.P(16), x1 = u.size.x - u.P(24), y1 = u.size.y - u.P(20) + u.P(6) * (1 - t);
    const Rect r{std::round(x1 - w), std::round(y1 - u.P(40)), x1, std::round(y1)};
    box(u, r, 10, a(IM_COL32(0x33, 0x2E, 0x28, 255)), a(IM_COL32(0x5A, 0x4C, 0x3A, 255)));
    const ImVec2 c{r.x0 + u.P(24), r.cy()};
    if (shown == Model::kBusy) {
        const float t0 = (float)std::fmod(ImGui::GetTime() * 5.0, 6.2831853);
        u.dl->PathArcTo(c, u.P(12) / 2, t0, t0 + 4.4f, 24);
        u.dl->PathStroke(a(col::kText), std::max(1.0f, 1.6f * u.s));
    } else line_icon(u, shown == Model::kBad ? Icon::kX : Icon::kCheck, c.x, c.y, 16, a(shown == Model::kBad ? col::kRed : col::kGreen));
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
    backdrop(u, side);

    // The top strip moves the window; the buttons on it come after, so they win.
    ImGui::SetNextItemAllowOverlap();
    const Hit top = hit(u, "drag", {0, 0, W, u.P(64)});
    a.drag_start = ImGui::IsItemActivated();
    a.dragging = top.held;
    if (icon_button(u, "close", {W - u.P(48), u.P(20), W - u.P(16), u.P(52)}, Icon::kX)) a.close = true;
    sidebar(u, v, m, a);

    const int p = (int)v.page;
    title(u, 20, side + u.P(32), u.P(36), kPages[p].name);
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
        case Page::kColour: end = colour(u, v, m, a, ar, y0); break;
        case Page::kPerformance: end = performance(u, v, m, a, ar, y0); break;
        case Page::kRegions: end = regions(u, v, m, a, ar, y0); break;
        case Page::kNight: end = night(u, v, m, a, ar, y0); break;
        case Page::kPresets: end = presets(u, v, m, a, ar, y0); break;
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
