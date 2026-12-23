// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
// Tiny test plugin for the new look (not part of the release): one window with a rounded box, the LumenGrid icon and
// Montserrat text, drawn the way the real settings window will be. Its menu also has "OpenGL check": the same window with
// the fallback for X-Plane before 12.4.4, and circles that show why the old round (i) icons stayed invisible.
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMMenus.h>
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMUtilities.h>
#include <XPStandardWidgets.h>
#include <XPWidgets.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "ui/gl_min.h"
#include "ui/xp_window.h"

namespace {

void log(const char* s) {
    char b[1024];
    std::snprintf(b, sizeof b, "LumenGrid UI test: %s\n", s);
    XPLMDebugString(b);
}

std::string g_fonts, g_xp_fonts;
ui::Window g_win, g_win_gl;
int g_clicks = 0;
bool g_switch = true;
constexpr int kW = 560, kH = 470;

void content(ui::Window& w, void*) {
    using namespace ui;
    const Fonts& f = w.fonts();
    auto P = [&](float v) { return std::round(w.px(v)); };
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(w.size());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 sz = w.size();
    dl->AddRectFilled({0, 0}, sz, col::kSidebar, P(12));

    // Top: icon, name, close. The rest of the strip moves the window.
    ImGui::SetCursorScreenPos({0, 0});
    ImGui::InvisibleButton("drag", {sz.x - P(56), P(60)});
    w.drag_with_last_item();
    lumengrid_icon(dl, {P(24), P(22)}, P(22));
    text(dl, f, kBold, P(17), {P(56), P(23)}, col::kText, "LumenGrid");
    ImGui::SetCursorScreenPos({sz.x - P(48), P(16)});
    if (ImGui::InvisibleButton("close", {P(32), P(32)})) w.show(false);
    if (ImGui::IsItemHovered()) dl->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::IsItemActive() ? col::kButton : col::kCard, P(8));
    const ImVec2 c{sz.x - P(32), P(32)};
    const float d = P(5), th = std::max(1.0f, w.px(1.5f));
    dl->AddLine({c.x - d, c.y - d}, {c.x + d, c.y + d}, col::kMenuText, th);
    dl->AddLine({c.x + d, c.y - d}, {c.x - d, c.y + d}, col::kMenuText, th);

    float y = P(80);
    const float x = P(24), right = sz.x - P(24);
    text(dl, f, kBold, P(20), {x, y}, col::kText, "The new look, first test");
    y += P(32);
    text(dl, f, kRegular, P(12), {x, y}, col::kDim, "Round corners, clear text and round amber dots? Then this works in your X-Plane.");
    y += P(32);

    // Card with every text style.
    dl->AddRectFilled({x, y}, {right, y + P(136)}, col::kCard, P(10));
    const struct { Weight w; float px; ImU32 c; const char* name; const char* s; } rows[] = {
        {kRegular, 12, col::kDim, "Regular 12", "Lower it for smaller, sharper dots."},
        {kMedium, 13, col::kMenuText, "Medium 13", "Overview, Lights, Colour, Performance"},
        {kSemiBold, 13, col::kText, "SemiBold 13", "Car parks and junction masts 125 %"},
        {kBold, 17, col::kText, "Bold 17", "S\xC3\xA3o Paulo, M\xC3\xBCnchen, A Coru\xC3\xB1" "a, \xC5\x81\xC3\xB3" "d\xC5\xBA"},
    };
    float ry = y + P(16);
    for (auto& r : rows) {
        text(dl, f, kRegular, P(12), {x + P(16), ry + P(1)}, col::kDim, r.name);
        text(dl, f, r.w, P(r.px), {x + P(120), ry}, r.c, r.s);
        ry += P(27);
    }
    y += P(152);

    // A switch and a button: do clicks arrive, does hover react?
    ImGui::SetCursorScreenPos({x, y + P(8)});
    if (ImGui::InvisibleButton("switch", {P(36), P(20)})) g_switch = !g_switch;
    dl->AddRectFilled({x, y + P(8)}, {x + P(36), y + P(28)}, g_switch ? col::kAmber : col::kButton, P(10));
    dl->AddCircleFilled({x + (g_switch ? P(26) : P(10)), y + P(18)}, w.px(7), g_switch ? col::kSidebar : col::kMenuText);
    text(dl, f, kMedium, P(13), {x + P(48), y + P(10)}, col::kText, g_switch ? "Switch is on" : "Switch is off");
    char b[160];
    std::snprintf(b, sizeof b, g_clicks == 1 ? "Clicked %d time" : "Clicked %d times", g_clicks);
    const float bw = P(152);
    ImGui::SetCursorScreenPos({right - bw, y});
    if (ImGui::InvisibleButton("button", {bw, P(36)})) ++g_clicks;
    dl->AddRectFilled({right - bw, y}, {right, y + P(36)}, ImGui::IsItemActive() ? col::kCard : ImGui::IsItemHovered() ? col::kButtonHot : col::kButton, P(8));
    const ImVec2 ts = text_size(f, kSemiBold, P(13), b);
    text(dl, f, kSemiBold, P(13), {right - bw / 2 - ts.x / 2, y + P(18) - ts.y / 2}, col::kText, b);
    y += P(52);

    // The exact colours, to compare in a screenshot.
    const struct { ImU32 c; const char* n; } sw[] = {{col::kSidebar, "171717"}, {col::kMain, "1C1C1C"}, {col::kCard, "282828"}, {col::kButton, "363636"},
                                                     {col::kDim, "818181"}, {col::kAmber, "F5B14C"}, {col::kText, "FFFFFF"}};
    const float cw = std::floor((right - x) / 7);
    for (int i = 0; i < 7; ++i) {
        const float sx = x + i * cw;
        dl->AddRectFilled({sx, y}, {sx + cw - P(8), y + P(28)}, sw[i].c, P(5));
        dl->AddRect({sx, y}, {sx + cw - P(8), y + P(28)}, col::kBorder, P(5));
        text(dl, f, kRegular, P(12), {sx + P(2), y + P(34)}, col::kDim, sw[i].n);
    }
    std::snprintf(b, sizeof b, "Drawn with %s, UI size %.0f %%, %.2f ms per frame", w.native() ? "X-Plane's own drawing" : "OpenGL (older X-Plane)", w.scale() * 100,
                  (w.build_us() + w.draw_us()) / 1000);
    text(dl, f, kRegular, P(12), {x, sz.y - P(30)}, col::kDim, b);
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void place(int& l, int& t, int dx) {
    int sl, st, sr, sb;
    XPLMGetScreenBoundsGlobal(&sl, &st, &sr, &sb);
    l = std::max(sl, std::min((sl + sr - kW) / 2 + dx, sr - kW));
    t = std::min(st - 40, (st + sb + kH) / 2);
}
void show_test() {
    if (!g_win.id()) {
        int l, t;
        place(l, t, 0);
        if (!g_win.create(l, t, kW, kH, g_fonts, g_xp_fonts, ui::Method::kAuto, content, nullptr, log)) return;
    }
    g_win.show(true);
}

// ---- OpenGL check --------------------------------------------------------------------------------------
void circle(float cx, float cy, float rad, bool clockwise) {
    ui::gl::Color4f(0.30f, 0.60f, 0.95f, 1.0f);
    ui::gl::Begin(ui::gl::TRIANGLE_FAN);
    ui::gl::Vertex2f(cx, cy);
    for (int k = 0; k <= 32; ++k) {
        const float a = (clockwise ? -k : k) * 0.19634954f;
        ui::gl::Vertex2f(cx + rad * std::cos(a), cy + rad * std::sin(a));
    }
    ui::gl::End();
}
void label(int x, int y, const char* s) {
    float white[3] = {1, 1, 1};
    XPLMDrawString(white, x, y, const_cast<char*>(s), nullptr, xplmFont_Proportional);
}
void gl_state(const char* where) {
    using namespace ui::gl;
    int prog = -1, fbo = -1, vp[4] = {}, ff = 0, cm = 0;
    GetIntegerv(CURRENT_PROGRAM, &prog);
    GetIntegerv(FRAMEBUFFER_BINDING, &fbo);
    GetIntegerv(VIEWPORT, vp);
    GetIntegerv(FRONT_FACE, &ff);
    GetIntegerv(CULL_FACE_MODE, &cm);
    char b[400];
    std::snprintf(b, sizeof b, "%s: OpenGL %s on %s, program %d, framebuffer %d, viewport %d,%d %dx%d, cull %d (front 0x%X, culls 0x%X), depth %d, stencil %d, scissor %d, blend %d, texture %d, error 0x%X",
                  where, (const char*)GetString(VERSION), (const char*)GetString(RENDERER), prog, fbo, vp[0], vp[1], vp[2], vp[3], IsEnabled(CULL_FACE), ff, cm,
                  IsEnabled(DEPTH_TEST), IsEnabled(STENCIL_TEST), IsEnabled(SCISSOR_TEST), IsEnabled(BLEND), IsEnabled(TEXTURE_2D), GetError());
    log(b);
}
XPLMWindowID g_circles = nullptr;
XPWidgetID g_widget = nullptr;
void circles_draw(XPLMWindowID id, void*) {
    int l, t, r, b;
    XPLMGetWindowGeometry(id, &l, &t, &r, &b);
    if (!ui::gl::load()) { label(l + 16, t - 40, "OpenGL calls not found"); return; }
    static bool once = false;
    XPLMSetGraphicsState(0, 0, 0, 0, 1, 0, 0);
    if (!once) { once = true; gl_state("own window"); }
    const float y = t - 50.0f;
    circle(l + 50.0f, y, 18, false);  // exactly the old (i) icon code
    XPLMSetGraphicsState(0, 0, 0, 0, 1, 0, 0);
    circle(l + 150.0f, y, 18, true);  // drawn the other way around
    XPLMSetGraphicsState(0, 0, 0, 0, 1, 0, 0);
    ui::gl::PushAttrib(ui::gl::ENABLE_BIT);
    ui::gl::Disable(ui::gl::CULL_FACE);
    ui::gl::Disable(ui::gl::STENCIL_TEST);
    if (ui::gl::UseProgram) ui::gl::UseProgram(0);
    circle(l + 250.0f, y, 18, false);  // no culling, no shader
    ui::gl::PopAttrib();
    label(l + 47, t - 90, "1"); label(l + 147, t - 90, "2"); label(l + 247, t - 90, "3");
    label(l + 16, t - 120, "Which of the blue circles 1, 2, 3 (and 4, 5) can you see?");
}
int eat_mouse(XPLMWindowID, int, int, XPLMMouseStatus, void*) { return 1; }
int eat_wheel(XPLMWindowID, int, int, int, int, void*) { return 1; }
void no_key(XPLMWindowID, char, XPLMKeyFlags, char, void*, int) {}
XPLMCursorStatus any_cursor(XPLMWindowID, int, int, void*) { return xplm_CursorDefault; }
int widget_circle(XPWidgetMessage msg, XPWidgetID id, intptr_t, intptr_t) {
    if (msg != xpMsg_Draw || !ui::gl::load()) return 0;
    int l, t, r, b;
    XPGetWidgetGeometry(id, &l, &t, &r, &b);
    static bool once = false;
    XPLMSetGraphicsState(0, 0, 0, 0, 1, 0, 0);
    if (!once) { once = true; gl_state("widget window"); }
    circle(l + 30.0f, (t + b) / 2.0f, 18, false);
    XPLMSetGraphicsState(0, 0, 0, 0, 1, 0, 0);
    circle(l + 130.0f, (t + b) / 2.0f, 18, true);
    return 1;
}
int widget_cb(XPWidgetMessage msg, XPWidgetID id, intptr_t, intptr_t) {
    if (msg == xpMessage_CloseButtonPushed) { XPHideWidget(id); return 1; }
    return 0;
}
void show_gl_check() {
    int l, t;
    if (!g_win_gl.id()) {
        place(l, t, 420);
        g_win_gl.create(l, t, kW, kH, g_fonts, g_xp_fonts, ui::Method::kOpenGL, content, nullptr, log);
    }
    g_win_gl.show(true);
    place(l, t, -560);
    if (!g_circles) {
        XPLMCreateWindow_t cw{};
        cw.structSize = sizeof cw;
        cw.left = l; cw.top = t; cw.right = l + 380; cw.bottom = t - 140;
        cw.drawWindowFunc = circles_draw;
        cw.handleMouseClickFunc = cw.handleRightClickFunc = eat_mouse;
        cw.handleKeyFunc = no_key;
        cw.handleCursorFunc = any_cursor;
        cw.handleMouseWheelFunc = eat_wheel;
        cw.decorateAsFloatingWindow = xplm_WindowDecorationRoundRectangle;
        cw.layer = xplm_WindowLayerFloatingWindows;
        g_circles = XPLMCreateWindowEx(&cw);
        if (g_circles) XPLMSetWindowTitle(g_circles, "OpenGL check");
    }
    if (g_circles) { XPLMSetWindowIsVisible(g_circles, 1); XPLMBringWindowToFront(g_circles); }
    if (!g_widget) {
        const int y = t - 200;
        g_widget = XPCreateWidget(l, y, l + 380, y - 130, 1, "OpenGL check (old window kind)", 1, nullptr, xpWidgetClass_MainWindow);
        XPSetWidgetProperty(g_widget, xpProperty_MainWindowHasCloseBoxes, 1);
        XPAddWidgetCallback(g_widget, widget_cb);
        XPCreateCustomWidget(l + 20, y - 30, l + 300, y - 80, 1, "", 0, g_widget, widget_circle);
        XPCreateWidget(l + 46, y - 90, l + 90, y - 108, 1, "4", 0, g_widget, xpWidgetClass_Caption);
        XPCreateWidget(l + 146, y - 90, l + 190, y - 108, 1, "5", 0, g_widget, xpWidgetClass_Caption);
    }
    XPShowWidget(g_widget);
}

void menu_cb(void*, void* item) {
    if ((intptr_t)item == 1) show_test();
    if ((intptr_t)item == 2) show_gl_check();
}
XPLMMenuID g_menu = nullptr;
XPLMFlightLoopID g_loop = nullptr;
// Opens the window by itself once the flight is running, then this loop ends.
float open_once(float, float, int, void*) { show_test(); return 0; }

}  // namespace

PLUGIN_API int XPluginStart(char* name, char* sig, char* desc) {
    std::strcpy(name, "LumenGrid UI test");
    std::strcpy(sig, "claude.lumengrid.uitest");
    std::strcpy(desc, "Test window for LumenGrid's new look. Delete its folder when done.");
    XPLMEnableFeature("XPLM_USE_NATIVE_PATHS", 1);
    char path[512] = {}, sys[512] = {};
    XPLMGetPluginInfo(XPLMGetMyID(), nullptr, path, nullptr, nullptr);
    XPLMGetSystemPath(sys);
    std::string dir = path;
    for (int i = 0; i < 2; ++i) dir = dir.substr(0, dir.find_last_of("\\/"));
#if defined(_WIN32)
    const std::string sep = "\\";
#else
    const std::string sep = "/";
#endif
    g_fonts = dir + sep + "fonts" + sep;
    g_xp_fonts = std::string(sys) + "Resources" + sep + "fonts" + sep;
    const int top = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "LumenGrid UI test", nullptr, 0);
    g_menu = XPLMCreateMenu("LumenGrid UI test", XPLMFindPluginsMenu(), top, menu_cb, nullptr);
    XPLMAppendMenuItem(g_menu, "Test window", (void*)1, 0);
    XPLMAppendMenuItem(g_menu, "OpenGL check", (void*)2, 0);
    std::string why;
    const bool native = ui::panel_graphics_available(&why);
    log((native ? std::string("started, X-Plane's own drawing is available") : "started, OpenGL only: " + why).c_str());
    XPLMCreateFlightLoop_t fl{sizeof(XPLMCreateFlightLoop_t), xplm_FlightLoop_Phase_AfterFlightModel, open_once, nullptr};
    g_loop = XPLMCreateFlightLoop(&fl);
    return 1;
}
PLUGIN_API void XPluginStop() {
    if (g_loop) XPLMDestroyFlightLoop(g_loop);
    g_win.destroy();
    g_win_gl.destroy();
    if (g_circles) XPLMDestroyWindow(g_circles);
    if (g_widget) XPDestroyWidget(g_widget, 1);
    if (g_menu) XPLMDestroyMenu(g_menu);
}
PLUGIN_API int XPluginEnable() { XPLMScheduleFlightLoop(g_loop, 3.0f, 1); return 1; }
PLUGIN_API void XPluginDisable() {
    g_win.show(false);
    g_win_gl.show(false);
}
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int, void*) {}
