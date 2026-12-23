// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// A LumenGrid window inside X-Plane: an XPLM window without X-Plane's frame, filled by Dear ImGui.
// Drawn with X-Plane's own Panel Graphics (12.4.4 and newer: native, no OpenGL), else with OpenGL.
// Costs nothing while hidden: X-Plane calls no callback of a hidden window, and there is no flight loop in here.
#include "ui/ui_core.h"

#include <XPLMDisplay.h>

#include <string>

namespace ui {

enum class Method { kAuto, kPanelGraphics, kOpenGL };

class Window {
public:
    using Build = void (*)(Window& w, void* user);  // makes the content; called at most once per frame while visible
    using Log = void (*)(const char* line);

    // Left/top in X-Plane's global units ("boxels"), sizes too. False if X-Plane did not make the window.
    bool create(int left, int top, int width, int height, const std::string& font_dir, const std::string& xp_font_dir, Method m, Build build, void* user, Log log,
                bool resizable = false);
    void destroy();
    ~Window() { destroy(); }

    void show(bool on);
    bool visible() const;
    XPLMWindowID id() const { return id_; }
    bool failed() const { return failed_; }             // its content could not be made: use something else
    unsigned draws() const { return draws_; }           // times X-Plane has drawn it since show(true)

    // Position and size, X-Plane units. `place` also brings a window back from VR or from a window of its own.
    void place(int left, int top, int width, int height);
    void limits(int min_w, int min_h);                  // for resizing by its edges
    void to_vr(int width, int height);
    void pop_out(bool on);                              // into a window of the operating system, and back
    bool popped_out() const;
    bool in_vr() const;
    void geometry(int& l, int& t, int& r, int& b) const;
    float text_width(Weight w, float em, const char* s);  // X-Plane units

    // For the content, inside `Build`:
    float scale() const { return scale_; }              // screen pixels per X-Plane unit (X-Plane's UI size setting)
    float px(float v) const { return v * scale_; }      // a design size at 100 % in screen pixels
    ImVec2 size() const { return size_; }               // of the window, screen pixels
    Fonts& fonts() { return fonts_; }
    bool native() const { return panel_; }              // Panel Graphics (true) or OpenGL (false)
    double build_us() const { return build_us_; }       // average time to make one frame's content
    double draw_us() const { return draw_us_; }         // average time to hand it to X-Plane
    void drag_with_last_item();                         // dragging the item just made moves the window
    void drag(bool start);                              // the same, every frame while something is dragged

private:
    static void draw_cb(XPLMWindowID, void*);
    static int click_cb(XPLMWindowID, int, int, XPLMMouseStatus, void*);
    static int right_cb(XPLMWindowID, int, int, XPLMMouseStatus, void*);
    static int wheel_cb(XPLMWindowID, int, int, int, int, void*);
    static XPLMCursorStatus cursor_cb(XPLMWindowID, int, int, void*);
    static void key_cb(XPLMWindowID, char, XPLMKeyFlags, char, void*, int);
    void draw();
    void frame();
    void textures(bool all_gone);
    void draw_panel();
    void draw_gl();
    void mouse_at(int x, int y);

    XPLMWindowID id_ = nullptr;
    ImGuiContext* ctx_ = nullptr;
    Fonts fonts_;
    Build build_ = nullptr;
    void* user_ = nullptr;
    Log log_ = nullptr;
    bool panel_ = false, down_ = false, failed_ = false, blur_ = false;
    unsigned draws_ = 0;
    int frames_ = 0;
    float scale_ = 1.0f;
    ImVec2 size_{};
    int l_ = 0, t_ = 0, r_ = 0, b_ = 0;
    int cycle_ = -1;
    double last_t_ = 0, mouse_t_ = -1e9, build_us_ = 0, draw_us_ = 0;
    int grab_mx_ = 0, grab_my_ = 0, grab_l_ = 0, grab_t_ = 0;
};

// Is X-Plane's native drawing there? `why` says what is missing.
bool panel_graphics_available(std::string* why = nullptr);

}  // namespace ui
