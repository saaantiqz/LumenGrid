// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// The controls of LumenGrid's windows: rows, sliders, switches, buttons, cards. Positions are screen pixels; the
// sizes given to these functions are design sizes at 100 % (P() turns them into pixels).
#include "ui/ui_core.h"

#include <cmath>
#include <string>
#include <vector>

namespace ui {

struct Rect {
    float x0, y0, x1, y1;
    float w() const { return x1 - x0; }
    float h() const { return y1 - y0; }
    float cx() const { return (x0 + x1) / 2; }
    float cy() const { return (y0 + y1) / 2; }
};

struct Ui {
    Fonts* fonts;
    float s;         // screen pixels per design pixel
    ImVec2 size;     // of the window
    ImDrawList* dl;  // where to draw now
    float P(float v) const { return std::round(v * s); }

    // One tooltip at a time, drawn last, over everything.
    const char* tip = nullptr;
    Rect tip_at{};

    // What the window looks like under the thing being drawn: greys, glow, and the glass drawn so far (glass()).
    float side = -1;  // width of the sidebar; below 0: no backdrop() yet
    struct Surface { Rect r; ImU32 color; bool grain; };
    std::vector<Surface> below;
    ImU32 halo(int a) const { return IM_COL32(255, 255, 255, fonts->linear ? a * 0.3f : a); }  // soft ring round a knob
};

ImU32 mix(ImU32 a, ImU32 b, float t);
// 0..1, moving to 1 while `on` in about 120 ms.
float fade(const char* id, bool on);

// ---- text; `cy` is the middle of the capital letters, `align` 0 left, 0.5 centred, 1 right of x ----
float width(const Ui& u, Weight w, float em, const char* s);
void label(Ui& u, Weight w, float em, float x, float cy, ImU32 color, const char* s, float align = 0);
void number(Ui& u, Weight w, float em, float x, float cy, ImU32 color, const char* s, float align = 0);  // all digits equally wide
float paragraph(Ui& u, Weight w, float em, float x, float y, float max_w, ImU32 color, const char* s, bool draw = true);  // returns its height
void caps(Ui& u, float x, float cy, const char* s);                                                         // small section label
void line_icon(Ui& u, Icon i, float cx, float cy, float size, ImU32 color);

// ---- controls; `id` must be unique in the window ----
struct Hit { bool clicked, hovered, held; };
Hit hit(Ui& u, const char* id, Rect r, bool enabled = true);
extern void (*g_hit_probe)(const char* id, Rect r);  // tests only: where every control is
void box(Ui& u, Rect r, float radius, ImU32 color, ImU32 border = 0);
// A see-through colour over what is below, drawn as the finished solid colour: looks the same however X-Plane mixes.
void glass(Ui& u, Rect r, float radius, ImU32 color, ImU32 border = 0, bool grain = false);
void card(Ui& u, Rect r);                                                                  // glass with a thin warm light on its top edge
void title(Ui& u, float em, float x, float cy, const char* s);                              // bold, white fading to cream
void backdrop(Ui& u, float side);                                                           // the whole window: two greys, amber glow, grain, edge
bool button(Ui& u, const char* id, Rect r, const char* text, bool enabled = true, Icon ic = Icon::kCount);
bool icon_button(Ui& u, const char* id, Rect r, Icon ic, float size = 18, ImU32 color = col::kIcon);
bool toggle(Ui& u, const char* id, float x1, float cy, bool& on);  // right edge at x1
bool segments(Ui& u, const char* id, Rect r, const char* const* names, int n, int& sel);
bool nav_item(Ui& u, const char* id, Rect r, Icon ic, const char* text, bool selected);
// A text box; `text` is UTF-8. True when Enter was pressed. `bad`: red edge. `max_chars` counts letters, not bytes.
bool edit(Ui& u, const char* id, Rect r, std::string& text, const char* hint, int max_chars, bool bad = false);
// A value that can be clicked to type an exact one: true with the typed text in `typed`. Right edge at x1.
bool typed_value(Ui& u, const char* id, float x1, float cy, float w, const char* shown, const char* start, std::string& typed);
// Popup menus: open_popup() on the click, popup() every frame. Returns the chosen entry or -1.
struct PopupItem { const char* name; Icon icon; bool checked; const char* note; };
void open_popup(const char* id);
int popup(Ui& u, const char* id, Rect anchor, float w, const PopupItem* items, int n, bool right_aligned);
// Whole steps lo..hi. Double-click: back to `def`. The mouse wheel moves it only if the pointer was already on it when
// the scrolling began.
bool slider(Ui& u, const char* id, Rect r, int& v, int lo, int hi, int def);
// The same, over a strip going from orange through the middle to white.
bool colour_slider(Ui& u, const char* id, Rect r, int& v, int lo, int hi, int def, ImU32 left, ImU32 mid, ImU32 right);
void info(Ui& u, const char* id, float cx, float cy, const char* text);  // (i) with a tooltip
void draw_tip(Ui& u);
void progress(Ui& u, Rect r, float t);

// A row in a card: name and description on the left; returns the row's height. Controls go right of `ctl_x`.
float row(Ui& u, const char* id, Rect card, float y, float ctl_w, const char* name, const char* desc, const char* tip, bool draw = true);

// Mouse wheel over a page: call once per frame inside the page after its controls.
float page_wheel(Ui& u);

}  // namespace ui
