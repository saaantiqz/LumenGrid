// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/xp_window.h"

#include <XPLMDataAccess.h>
#include <XPLMGraphics.h>
#include <XPLMProcessing.h>
#include <XPLMUtilities.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

#include "ui/gl_min.h"
#include "ui/panel_api.h"

namespace ui {
namespace {

static_assert(sizeof(ImDrawVert) == 20 && offsetof(ImDrawVert, uv) == 8 && offsetof(ImDrawVert, col) == 16, "Panel Graphics takes ImGui's vertices as they are");
static_assert(sizeof(ImDrawIdx) == 2, "Panel Graphics takes 16-bit indices");

double now_us() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

PanelApi g_panel;
std::string g_panel_why;

void panel_init() {
    static bool done = false;
    if (done) return;
    done = true;
    int xp = 0, sdk = 0;
    XPLMHostApplicationID host;
    XPLMGetVersions(&xp, &sdk, &host);
    // The first betas of 12.4.4 (up to b2, build 124412) placed the drawing differently: OpenGL there.
    XPLMDataRef build = XPLMFindDataRef("sim/version/xplane_internal_version");
    const int b = build ? XPLMGetDatai(build) : 0;
    if (sdk < 440) { g_panel_why = "X-Plane is older than 12.4.4"; return; }
    if (b > 0 && b <= 124412) { g_panel_why = "early beta of X-Plane 12.4.4"; return; }
    auto get = [&](auto& f, const char* name) {
        f = (std::remove_reference_t<decltype(f)>)XPLMFindSymbol(name);
        if (!f && g_panel_why.empty()) g_panel_why = std::string(name) + " is missing";
    };
    get(g_panel.TransformPush, "XPLMTransformPush");
    get(g_panel.TransformPop, "XPLMTransformPop");
    get(g_panel.TransformTranslate, "XPLMTransformTranslate");
    get(g_panel.TransformScale, "XPLMTransformScale");
    get(g_panel.CreateTexture, "XPLMCreateTexture");
    get(g_panel.DestroyTexture, "XPLMDestroyTexture");
    get(g_panel.DrawCalls, "XPLMDrawCalls");
    g_panel.ok = g_panel_why.empty();
}

float ui_scale() {
    static XPLMDataRef dr = XPLMFindDataRef("sim/graphics/misc/user_interface_scale");
    const float s = dr ? XPLMGetDataf(dr) : 1.0f;
    return s >= 0.5f && s <= 8.0f ? s : 1.0f;
}

}  // namespace

bool panel_graphics_available(std::string* why) {
    panel_init();
    if (why) *why = g_panel_why;
    return g_panel.ok;
}

bool Window::create(int left, int top, int width, int height, const std::string& font_dir, const std::string& xp_font_dir, Method m, Build build, void* user, Log log) {
    destroy();
    build_ = build; user_ = user; log_ = log;
    CreateWindow440 cw{};
    XPLMCreateWindow_t& p = cw.base;
    p.left = left; p.top = top; p.right = left + width; p.bottom = top - height;
    p.visible = 0;
    p.drawWindowFunc = draw_cb;
    p.handleMouseClickFunc = click_cb;
    p.handleRightClickFunc = right_cb;
    p.handleKeyFunc = key_cb;
    p.handleCursorFunc = cursor_cb;
    p.handleMouseWheelFunc = wheel_cb;
    p.refcon = this;
    p.decorateAsFloatingWindow = xplm_WindowDecorationSelfDecorated;
    p.layer = xplm_WindowLayerFloatingWindows;
    std::string why = "asked for";
    panel_ = m != Method::kOpenGL && panel_graphics_available(&why);
    if (panel_) {
        p.structSize = (int)sizeof cw;
        cw.content_type = kContentPanelGraphics;
        id_ = XPLMCreateWindowEx(&p);
        if (!id_) { panel_ = false; why = "X-Plane did not make a Panel Graphics window"; }
    }
    if (!id_ && m != Method::kPanelGraphics) {
        p.structSize = (int)sizeof p;
        id_ = XPLMCreateWindowEx(&p);
    }
    if (!id_) { if (log_) log_("window: ERROR: X-Plane did not make the window"); return false; }
    XPLMSetWindowPositioningMode(id_, xplm_WindowPositionFree, -1);
    ImGuiContext* before = ImGui::GetCurrentContext();
    ctx_ = create_context(font_dir, xp_font_dir, fonts_);
    ImGui::SetCurrentContext(before);
    if (log_) {
        char b[700];
        std::snprintf(b, sizeof b, "window: made at %d,%d (%dx%d), drawn with %s%s%s, font: %s, UI scale %.2f", left, top, width, height,
                      panel_ ? "Panel Graphics (native)" : "OpenGL", panel_ ? "" : " because: ", panel_ ? "" : why.c_str(), fonts_.note.c_str(), ui_scale());
        log_(b);
    }
    frames_ = 0; cycle_ = -1; down_ = false; mouse_t_ = -1e9;
    return true;
}

void Window::destroy() {
    if (id_) { XPLMDestroyWindow(id_); id_ = nullptr; }
    if (ctx_) {
        ImGuiContext* before = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(ctx_);
        textures(true);
        ImGui::DestroyContext(ctx_);
        ImGui::SetCurrentContext(before == ctx_ ? nullptr : before);
        ctx_ = nullptr;
    }
}

void Window::show(bool on) {
    if (!id_) return;
    XPLMSetWindowIsVisible(id_, on ? 1 : 0);
    if (on) XPLMBringWindowToFront(id_);
    last_t_ = 0;
    down_ = false;
}
bool Window::visible() const { return id_ && XPLMGetWindowIsVisible(id_); }

void Window::drag_with_last_item() {
    if (!id_ || !ImGui::IsItemActive() || XPLMWindowIsInVR(id_)) return;  // in VR, X-Plane moves windows itself
    int mx, my;
    XPLMGetMouseLocationGlobal(&mx, &my);
    if (ImGui::IsItemActivated()) { grab_mx_ = mx; grab_my_ = my; grab_l_ = l_; grab_t_ = t_; }
    const int l = grab_l_ + mx - grab_mx_, t = grab_t_ + my - grab_my_;
    if (l != l_ || t != t_) XPLMSetWindowGeometry(id_, l, t, l + r_ - l_, t - (t_ - b_));
}

// ---- input: X-Plane's callbacks only queue events, the next frame uses them ---------------------------
void Window::mouse_at(int x, int y) {
    int l, t, r, b;
    XPLMGetWindowGeometry(id_, &l, &t, &r, &b);
    ImGui::GetIO().AddMousePosEvent((x - l) * scale_, (t - y) * scale_);
    mouse_t_ = now_us();
}
namespace {
struct Use {  // makes a window's ImGui context current, and puts the other one back
    ImGuiContext* before;
    explicit Use(ImGuiContext* c) : before(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(c); }
    ~Use() { ImGui::SetCurrentContext(before); }
};
}  // namespace
int Window::click_cb(XPLMWindowID, int x, int y, XPLMMouseStatus m, void* u) {
    Window& w = *(Window*)u;
    Use use(w.ctx_);
    w.mouse_at(x, y);
    if (m == xplm_MouseDown) { XPLMBringWindowToFront(w.id_); w.down_ = true; ImGui::GetIO().AddMouseButtonEvent(0, true); }
    if (m == xplm_MouseUp) { w.down_ = false; ImGui::GetIO().AddMouseButtonEvent(0, false); }
    return 1;  // never through to the sim
}
int Window::right_cb(XPLMWindowID, int, int, XPLMMouseStatus, void*) { return 1; }
int Window::wheel_cb(XPLMWindowID, int x, int y, int wheel, int clicks, void* u) {
    Window& w = *(Window*)u;
    Use use(w.ctx_);
    w.mouse_at(x, y);
    ImGui::GetIO().AddMouseWheelEvent(wheel == 1 ? (float)clicks : 0.0f, wheel == 1 ? 0.0f : (float)clicks);
    return 1;
}
XPLMCursorStatus Window::cursor_cb(XPLMWindowID, int x, int y, void* u) {
    Window& w = *(Window*)u;
    Use use(w.ctx_);
    w.mouse_at(x, y);
    return xplm_CursorDefault;
}
void Window::key_cb(XPLMWindowID, char, XPLMKeyFlags, char, void*, int) {}

// ---- drawing ------------------------------------------------------------------------------------------
void Window::draw_cb(XPLMWindowID, void* u) { ((Window*)u)->draw(); }

void Window::frame() {
    ImGuiIO& io = ImGui::GetIO();
    const double t = now_us();
    io.DeltaTime = last_t_ > 0 ? (float)std::clamp((t - last_t_) / 1e6, 1e-4, 0.1) : 1.0f / 60.0f;
    last_t_ = t;
    size_ = ImVec2(std::round((r_ - l_) * scale_), std::round((t_ - b_) * scale_));
    io.DisplaySize = size_;
    io.DisplayFramebufferScale = ImVec2(1, 1);
    if (!down_ && t - mouse_t_ > 0.15e6) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);  // the mouse left (X-Plane does not say so)
    ImGui::NewFrame();
    build_(*this, user_);
    ImGui::Render();
}

void Window::draw() {
    if (!ctx_) return;
    Use use(ctx_);
    const double t0 = now_us();
    // The first frames also make the letters, so they do not count.
    auto average = [this](double& a, double v) { if (frames_ == 10) a = v; else if (frames_ > 10) a += (v - a) * 0.05; };
    XPLMGetWindowGeometry(id_, &l_, &t_, &r_, &b_);
    scale_ = ui_scale();
    const int cyc = XPLMGetCycleNumber();
    double t1 = t0;
    if (cyc != cycle_ || !ImGui::GetDrawData()) {  // X-Plane may draw a window more than once per frame
        cycle_ = cyc;
        frame();
        t1 = now_us();
        average(build_us_, t1 - t0);
    }
    if (panel_) draw_panel(); else draw_gl();
    average(draw_us_, now_us() - t1);
    if (frames_ < 1000) ++frames_;
}

// Font textures: made, refreshed and removed when ImGui asks. Both ways of drawing get a whole new picture on a
// change; that only happens when a new letter or size shows up for the first time.
void Window::textures(bool all_gone) {
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
        const bool make = !all_gone && (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates);
        const bool drop = (all_gone && tex->TexID != ImTextureID_Invalid) || (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0);
        if (!make && !drop) continue;
        if (tex->TexID != ImTextureID_Invalid) {
            if (panel_) g_panel.DestroyTexture((void*)(intptr_t)tex->TexID);
            else if (gl::load()) { const unsigned id = (unsigned)tex->TexID; gl::DeleteTextures(1, &id); }
            tex->SetTexID(ImTextureID_Invalid);
        }
        if (make) {
            if (panel_) tex->SetTexID((ImTextureID)(intptr_t)g_panel.CreateTexture((const unsigned char*)tex->GetPixels(), tex->Width, tex->Height));
            else {
                int id = 0;
                XPLMGenerateTextureNumbers(&id, 1);
                XPLMBindTexture2d(id, 0);
                gl::PixelStorei(gl::UNPACK_ROW_LENGTH, 0);
                gl::PixelStorei(gl::UNPACK_ALIGNMENT, 4);
                gl::TexParameteri(gl::TEXTURE_2D, gl::MIN_FILTER, gl::LINEAR);
                gl::TexParameteri(gl::TEXTURE_2D, gl::MAG_FILTER, gl::LINEAR);
                gl::TexParameteri(gl::TEXTURE_2D, gl::WRAP_S, gl::CLAMP_TO_EDGE);
                gl::TexParameteri(gl::TEXTURE_2D, gl::WRAP_T, gl::CLAMP_TO_EDGE);
                gl::TexImage2D(gl::TEXTURE_2D, 0, gl::RGBA, tex->Width, tex->Height, 0, gl::RGBA, gl::UBYTE, tex->GetPixels());
                tex->SetTexID((ImTextureID)id);
            }
            tex->SetStatus(ImTextureStatus_OK);
        } else tex->SetStatus(ImTextureStatus_Destroyed);
    }
}

void Window::draw_panel() {
    textures(false);
    const ImDrawData* dd = ImGui::GetDrawData();
    g_panel.TransformPush();
    // ImGui works in screen pixels from the top left. The corner goes on a whole pixel, so text stays sharp.
    g_panel.TransformTranslate(std::round(l_ * scale_) / scale_, std::round(t_ * scale_) / scale_);
    g_panel.TransformScale(1.0f / scale_, -1.0f / scale_);
    static std::vector<PanelDrawCall> calls;
    for (const ImDrawList* dl : dd->CmdLists) {
        calls.clear();
        for (const ImDrawCmd& c : dl->CmdBuffer) {
            void* tex = c.UserCallback ? nullptr : (void*)(intptr_t)c.GetTexID();
            if (!tex || !c.ElemCount) continue;  // X-Plane does not survive a missing texture
            calls.push_back({tex, {c.ClipRect.x, c.ClipRect.y, c.ClipRect.z, c.ClipRect.w}, (int)c.IdxOffset, (int)c.ElemCount, (int)c.VtxOffset});
        }
        if (calls.empty()) continue;
        const PanelMesh mesh{dl->VtxBuffer.Size, (const float*)dl->VtxBuffer.Data, dl->IdxBuffer.Size, dl->IdxBuffer.Data};
        g_panel.DrawCalls(&mesh, (int)calls.size(), calls.data());
    }
    g_panel.TransformPop();
}

void Window::draw_gl() {
    if (!gl::load()) return;
    textures(false);
    const ImDrawData* dd = ImGui::GetDrawData();
    // Clip rectangles are in the pixels of whatever X-Plane draws into: through its matrices and viewport.
    static XPLMDataRef dr_mv = XPLMFindDataRef("sim/graphics/view/modelview_matrix"), dr_pr = XPLMFindDataRef("sim/graphics/view/projection_matrix"),
                       dr_vp = XPLMFindDataRef("sim/graphics/view/viewport");
    float mv[16] = {}, pr[16] = {};
    int vp[4] = {};
    XPLMGetDatavf(dr_mv, mv, 0, 16);
    XPLMGetDatavf(dr_pr, pr, 0, 16);
    XPLMGetDatavi(dr_vp, vp, 0, 4);  // left, bottom, right, top
    const float ox = std::round(l_ * scale_) / scale_, oy = std::round(t_ * scale_) / scale_;
    auto to_fb = [&](float x, float y, float& fx, float& fy) {
        const float v[4] = {ox + x / scale_, oy - y / scale_, 0, 1};
        float e[4], c[4];
        for (int i = 0; i < 4; ++i) e[i] = mv[i] * v[0] + mv[4 + i] * v[1] + mv[8 + i] * v[2] + mv[12 + i] * v[3];
        for (int i = 0; i < 4; ++i) c[i] = pr[i] * e[0] + pr[4 + i] * e[1] + pr[8 + i] * e[2] + pr[12 + i] * e[3];
        const float w = c[3] != 0 ? c[3] : 1;
        fx = (c[0] / w * 0.5f + 0.5f) * (vp[2] - vp[0]) + vp[0];
        fy = (c[1] / w * 0.5f + 0.5f) * (vp[3] - vp[1]) + vp[1];
    };
    XPLMSetGraphicsState(0, 1, 0, 0, 1, 0, 0);
    gl::PushAttrib(gl::ENABLE_BIT | gl::COLOR_BUFFER_BIT | gl::TRANSFORM_BIT | gl::SCISSOR_BIT | gl::TEXTURE_BIT);
    gl::PushClientAttrib(gl::CLIENT_ALL);
    if (gl::UseProgram) gl::UseProgram(0);
    if (gl::BindBuffer) { gl::BindBuffer(gl::ARRAY_BUFFER, 0); gl::BindBuffer(gl::ELEMENT_ARRAY_BUFFER, 0); }
    // X-Plane may draw into an upside-down picture, which turns every shape's direction around: no culling.
    gl::Disable(gl::CULL_FACE);
    gl::Disable(gl::STENCIL_TEST);
    gl::Enable(gl::SCISSOR_TEST);
    if (gl::BlendFuncSeparate) gl::BlendFuncSeparate(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA, gl::ONE, gl::ONE_MINUS_SRC_ALPHA);
    gl::TexEnvi(gl::TEXTURE_ENV, gl::TEXTURE_ENV_MODE, gl::MODULATE);
    gl::EnableClientState(gl::VERTEX_ARRAY);
    gl::EnableClientState(gl::TEXCOORD_ARRAY);
    gl::EnableClientState(gl::COLOR_ARRAY);
    gl::MatrixMode(gl::MODELVIEW);
    gl::PushMatrix();
    gl::Translatef(ox, oy, 0);
    gl::Scalef(1.0f / scale_, -1.0f / scale_, 1.0f);
    for (const ImDrawList* dl : dd->CmdLists) {
        const char* v = (const char*)dl->VtxBuffer.Data;
        for (const ImDrawCmd& c : dl->CmdBuffer) {
            if (c.UserCallback || !c.ElemCount) continue;
            float x0, y0, x1, y1;
            to_fb(c.ClipRect.x, c.ClipRect.y, x0, y0);
            to_fb(c.ClipRect.z, c.ClipRect.w, x1, y1);
            const int sx = (int)std::floor(std::min(x0, x1) + 0.5f), sy = (int)std::floor(std::min(y0, y1) + 0.5f);
            const int sw = (int)std::floor(std::max(x0, x1) + 0.5f) - sx, sh = (int)std::floor(std::max(y0, y1) + 0.5f) - sy;
            if (sw <= 0 || sh <= 0) continue;
            gl::Scissor(sx, sy, sw, sh);
            const char* p = v + (size_t)c.VtxOffset * sizeof(ImDrawVert);
            gl::VertexPointer(2, gl::FLOAT_T, sizeof(ImDrawVert), p + offsetof(ImDrawVert, pos));
            gl::TexCoordPointer(2, gl::FLOAT_T, sizeof(ImDrawVert), p + offsetof(ImDrawVert, uv));
            gl::ColorPointer(4, gl::UBYTE, sizeof(ImDrawVert), p + offsetof(ImDrawVert, col));
            XPLMBindTexture2d((int)c.GetTexID(), 0);
            gl::DrawElements(gl::TRIANGLES, (int)c.ElemCount, gl::USHORT, dl->IdxBuffer.Data + c.IdxOffset);
        }
    }
    gl::PopMatrix();
    gl::PopClientAttrib();
    gl::PopAttrib();
    XPLMSetGraphicsState(0, 1, 0, 0, 1, 0, 0);  // tells X-Plane's own bookkeeping where things stand
}

}  // namespace ui
