// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "fake_xp/fake_xplm.h"

#include <XPLMCamera.h>
#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMInstance.h>
#include <XPLMMenus.h>
#include <XPLMPlugin.h>
#include <XPLMPlanes.h>
#include <XPLMProcessing.h>
#include <XPLMScenery.h>
#include <XPLMUtilities.h>
#include <XPStandardWidgets.h>
#include <XPWidgets.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <set>

#include "common/geo.h"
#include "common/xp_orient.h"
#include "ui/gl_min.h"
#include "ui/panel_api.h"

namespace fake {
Config cfg;
int errors = 0, draw_calls = 0, vertices = 0, sim_keys = 0, sim_clicks = 0, widgets_made = 0, instances = 0;
bool refuse_windows = false, never_draw = false;
std::string widget_texts, log_text, off_main;
static const std::thread::id g_main_thread = std::this_thread::get_id();
static std::mutex g_off_mx;
static void here(const char* call) {
    if (std::this_thread::get_id() == g_main_thread) return;
    std::lock_guard<std::mutex> lk(g_off_mx);
    if (off_main.empty()) { off_main = call; std::printf("MISUSE: %s called from another thread than the main one\n", call); }
}
size_t placements = 0;
void finish_loads();
namespace {
struct Win { XPLMCreateWindow_t p; int content = 0, mode = 0; };
std::vector<Win*> g_wins;  // back to front
std::vector<uint8_t> g_fb;
int W = 0, H = 0, g_cycle = 1, g_mx = -1, g_my = -1;
Win *g_grab = nullptr, *g_focus = nullptr, *g_now = nullptr;
enum { kNone, kPanel, kGl } g_drawing = kNone;
void bad(const char* s) { ++errors; std::printf("MISUSE: %s\n", s); }

// ---- Panel Graphics in software ----
struct Xf { float a = 1, d = 1, x = 0, y = 0; };
std::vector<Xf> g_xf{Xf{}};
struct Tex { int w, h; std::vector<uint8_t> px; };
std::set<Tex*> g_tex;
void push() { if (g_drawing != kPanel) bad("TransformPush outside a panel draw callback"); g_xf.push_back(g_xf.back()); }
void pop() { if (g_xf.size() < 2) bad("TransformPop without push"); else g_xf.pop_back(); }
void translate(float dx, float dy) { Xf& t = g_xf.back(); t.x += t.a * dx; t.y += t.d * dy; }
void scale(float sx, float sy) { Xf& t = g_xf.back(); t.a *= sx; t.d *= sy; }
void* tex_make(const unsigned char* p, int w, int h) { Tex* t = new Tex{w, h, {p, p + (size_t)w * h * 4}}; g_tex.insert(t); return t; }
void tex_drop(void* p) { if (!g_tex.erase((Tex*)p)) bad("DestroyTexture with an unknown texture"); else delete (Tex*)p; }

float to_linear(float v) {
    static const std::vector<float> t = [] { std::vector<float> o(4097); for (int i = 0; i <= 4096; ++i) { const float c = i / 4096.0f; o[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); } return o; }();
    return t[(int)(std::clamp(v, 0.0f, 1.0f) * 4096 + 0.5f)];
}
uint8_t to_srgb(float v) {
    static const std::vector<uint8_t> t = [] { std::vector<uint8_t> o(65537); for (int i = 0; i <= 65536; ++i) { const float c = i / 65536.0f; o[i] = (uint8_t)std::lround(255 * (c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f)); } return o; }();
    return t[(int)(std::clamp(v, 0.0f, 1.0f) * 65536 + 0.5f)];
}

struct V { double x, y; float u, v; float c[4]; };
void sample(const Tex& t, float u, float v, float* o) {
    const float x = u * t.w - 0.5f, y = v * t.h - 0.5f;
    const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    const float fx = x - x0, fy = y - y0;
    for (int k = 0; k < 4; ++k) {
        auto at = [&](int i, int j) { return (float)t.px[((size_t)std::clamp(j, 0, t.h - 1) * t.w + std::clamp(i, 0, t.w - 1)) * 4 + k]; };
        o[k] = ((at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy) / 255.0f;
    }
}
// One triangle with a graphics card's fill rule (shared edges are drawn once), clip rectangle in pixels.
void tri(V a, V b, V c, const Tex& t, int cx0, int cy0, int cx1, int cy1) {
    auto fix = [](double v) { return (int64_t)std::llround(v * 256); };
    int64_t X[3] = {fix(a.x), fix(b.x), fix(c.x)}, Y[3] = {fix(a.y), fix(b.y), fix(c.y)};
    int64_t area = (X[1] - X[0]) * (Y[2] - Y[0]) - (Y[1] - Y[0]) * (X[2] - X[0]);
    if (!area || !cfg.paint) return;
    if (area < 0) { std::swap(b, c); std::swap(X[1], X[2]); std::swap(Y[1], Y[2]); area = -area; }
    const int x0 = std::max<int>(cx0, (int)(std::min({X[0], X[1], X[2]}) >> 8)), x1 = std::min<int>(cx1, (int)(std::max({X[0], X[1], X[2]}) >> 8) + 1);
    const int y0 = std::max<int>(cy0, (int)(std::min({Y[0], Y[1], Y[2]}) >> 8)), y1 = std::min<int>(cy1, (int)(std::max({Y[0], Y[1], Y[2]}) >> 8) + 1);
    const V* v[3] = {&a, &b, &c};
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const int64_t px = x * 256 + 128, py = y * 256 + 128;
            double w[3];
            bool in = true;
            for (int i = 0; i < 3 && in; ++i) {  // weight of corner i from the edge across it
                const int j = (i + 1) % 3, k = (i + 2) % 3;
                const int64_t dx = X[k] - X[j], dy = Y[k] - Y[j], e = dx * (py - Y[j]) - dy * (px - X[j]);
                in = e > 0 || (e == 0 && (dy < 0 || (dy == 0 && dx > 0)));
                w[i] = (double)e / area;
            }
            if (!in) continue;
            float u = 0, tv = 0, col[4] = {}, s[4];
            for (int i = 0; i < 3; ++i) {
                u += (float)w[i] * v[i]->u; tv += (float)w[i] * v[i]->v;
                for (int k = 0; k < 4; ++k) col[k] += (float)w[i] * v[i]->c[k];
            }
            sample(t, u, tv, s);
            const float al = col[3] * s[3];
            uint8_t* d = &g_fb[((size_t)y * W + x) * 4];
            // X-Plane 12.4.4 mixes see-through colours in linear light (measured on a screenshot, 2026-12-23): thin white over
            // a dark window comes out much brighter than in a picture editor.
            for (int k = 0; k < 3; ++k) d[k] = to_srgb(to_linear(col[k] * s[k]) * al + to_linear(d[k] / 255.0f) * (1 - al));
        }
}
void draw(const ui::PanelMesh* m, int n, const ui::PanelDrawCall* dc) {
    if (g_drawing != kPanel) { bad("DrawCalls outside a panel draw callback"); return; }
    const Xf xf = g_xf.back();
    vertices += m->vertex_count;
    auto to = [&](float x, float y, double& ox, double& oy) { ox = (xf.x + (double)xf.a * x) * cfg.scale; oy = H - (xf.y + (double)xf.d * y) * cfg.scale; };
    for (int i = 0; i < n; ++i) {
        const ui::PanelDrawCall& c = dc[i];
        ++draw_calls;
        if (!g_tex.count((Tex*)c.tex_ref)) { bad("draw call with an unknown texture"); continue; }
        if (c.element_count % 3 || c.idx_offset + c.element_count > m->index_count) { bad("draw call with wrong indices"); continue; }
        double ax, ay, bx, by;
        to(c.scissors[0], c.scissors[1], ax, ay); to(c.scissors[2], c.scissors[3], bx, by);
        const int x0 = std::clamp((int)std::lround(std::min(ax, bx)), 0, W), x1 = std::clamp((int)std::lround(std::max(ax, bx)), 0, W);
        const int y0 = std::clamp((int)std::lround(std::min(ay, by)), 0, H), y1 = std::clamp((int)std::lround(std::max(ay, by)), 0, H);
        for (int e = 0; e < c.element_count; e += 3) {
            V v[3];
            for (int k = 0; k < 3; ++k) {
                const int idx = m->indices[c.idx_offset + e + k] + c.vtx_offset;
                if (idx >= m->vertex_count) { bad("index past the vertices"); return; }
                const float* p = m->vertices + idx * 5;
                to(p[0], p[1], v[k].x, v[k].y);
                v[k].u = p[2]; v[k].v = p[3];
                uint8_t cc[4];
                std::memcpy(cc, p + 4, 4);
                for (int q = 0; q < 4; ++q) v[k].c[q] = cc[q] / 255.0f;
            }
            tri(v[0], v[1], v[2], *(const Tex*)c.tex_ref, x0, y0, x1, y1);
        }
    }
}

// ---- OpenGL (Windows): a hidden window, drawing into a texture of the screen's size ----
bool g_gl = false;
#if defined(_WIN32)
bool gl_begin() {
    HWND h = CreateWindowA("STATIC", "fake", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    HDC dc = GetDC(h);
    using namespace ui::gl;
    LoadLibraryA("opengl32.dll");
    HMODULE m = GetModuleHandleA("opengl32.dll");
    PIXELFORMATDESCRIPTOR pf{};
    pf.nSize = sizeof pf; pf.nVersion = 1; pf.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL; pf.cColorBits = 32;
    SetPixelFormat(dc, ChoosePixelFormat(dc, &pf), &pf);
    auto make = (HGLRC(WINAPI*)(HDC))(void*)GetProcAddress(m, "wglCreateContext");
    auto cur = (BOOL(WINAPI*)(HDC, HGLRC))(void*)GetProcAddress(m, "wglMakeCurrent");
    auto ext = (PROC(WINAPI*)(LPCSTR))(void*)GetProcAddress(m, "wglGetProcAddress");
    HGLRC rc = make ? make(dc) : nullptr;
    if (!rc || !cur(dc, rc) || !load()) return false;
    auto gen = (void(__stdcall*)(int, unsigned*))(void*)ext("glGenFramebuffers");
    auto bind = (void(__stdcall*)(unsigned, unsigned))(void*)ext("glBindFramebuffer");
    auto att = (void(__stdcall*)(unsigned, unsigned, unsigned, unsigned, int))(void*)ext("glFramebufferTexture2D");
    if (!gen || !bind || !att) return false;
    int tex = 0;
    unsigned fbo = 0;
    XPLMGenerateTextureNumbers(&tex, 1);
    XPLMBindTexture2d(tex, 0);
    TexParameteri(TEXTURE_2D, MIN_FILTER, LINEAR);
    TexImage2D(TEXTURE_2D, 0, RGBA, W, H, 0, RGBA, UBYTE, nullptr);
    gen(1, &fbo); bind(0x8D40, fbo); att(0x8D40, 0x8CE0, TEXTURE_2D, (unsigned)tex, 0);
    return true;
}
template <class F> F glf(const char* n) { return (F)(void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), n); }
void gl_ready() {
    using namespace ui::gl;
    glf<void(__stdcall*)(int, int, int, int)>("glViewport")(0, 0, W, H);
    MatrixMode(0x1701);
    glf<void(__stdcall*)()>("glLoadIdentity")();
    glf<void(__stdcall*)(double, double, double, double, double, double)>("glOrtho")(0, cfg.w, cfg.gl_flipped ? cfg.h : 0, cfg.gl_flipped ? 0 : cfg.h, -1, 1);
    MatrixMode(MODELVIEW);
    glf<void(__stdcall*)()>("glLoadIdentity")();
    if (cfg.gl_flipped) Enable(CULL_FACE); else Disable(CULL_FACE);
}
void gl_copy(bool to_gl) {  // between our picture (top row first) and OpenGL's
    std::vector<uint8_t> t(g_fb.size());
    auto flip = [&](const uint8_t* s, uint8_t* d) { for (int y = 0; y < H; ++y) std::memcpy(d + (size_t)y * W * 4, s + (size_t)(cfg.gl_flipped ? y : H - 1 - y) * W * 4, (size_t)W * 4); };
    using namespace ui::gl;
    if (to_gl) {
        flip(g_fb.data(), t.data());
        PixelStorei(UNPACK_ALIGNMENT, 4);
        glf<void(__stdcall*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*)>("glTexSubImage2D")(TEXTURE_2D, 0, 0, 0, W, H, RGBA, UBYTE, t.data());
    } else {
        glf<void(__stdcall*)(int, int, int, int, unsigned, unsigned, void*)>("glReadPixels")(0, 0, W, H, RGBA, UBYTE, t.data());
        flip(t.data(), g_fb.data());
        for (size_t i = 3; i < g_fb.size(); i += 4) g_fb[i] = 255;
    }
}
int g_screen_tex = 1;
#else
bool gl_begin() { return false; }
void gl_ready() {}
void gl_copy(bool) {}
int g_screen_tex = 0;
#endif

struct Loop { XPLMCreateFlightLoop_t p; bool on = false; };
std::vector<Loop*> g_loops;
struct Item { XPLMMenuHandler_f f; void* mref; void* ref; std::string name; };
std::vector<Item> g_items;
XPLMMenuHandler_f g_handler = nullptr;

Win* under(int x, int y) {
    for (size_t i = g_wins.size(); i-- > 0;) {
        Win* w = g_wins[i];
        if (w->p.visible && x >= w->p.left && x < w->p.right && y <= w->p.top && y > w->p.bottom) return w;
    }
    return nullptr;
}
}  // namespace

bool begin() {
    W = (int)std::lround(cfg.w * cfg.scale); H = (int)std::lround(cfg.h * cfg.scale);
    g_fb.assign((size_t)W * H * 4, 255);
    g_gl = gl_begin();
    return true;
}
void mouse(int x, int y) { g_mx = x; g_my = y; }
void button(bool down) {
    Win* w = down ? under(g_mx, g_my) : g_grab;
    g_grab = down ? w : nullptr;
    if (!w && down) { ++sim_clicks; focus_sim(); }
    if (w) w->p.handleMouseClickFunc(w, g_mx, g_my, down ? xplm_MouseDown : xplm_MouseUp, w->p.refcon);
}
void wheel(int clicks) { if (Win* w = under(g_mx, g_my)) w->p.handleMouseWheelFunc(w, g_mx, g_my, 0, clicks, w->p.refcon); }
void frame() {
    ++g_cycle;
    finish_loads();
    draw_calls = vertices = 0;
    for (size_t i = 0; i < g_loops.size(); ++i) {
        Loop* l = g_loops[i];
        if (l->on) l->on = l->p.callbackFunc(0.02f, 0.02f, g_cycle, l->p.refcon) != 0;
    }
    if (g_grab) g_grab->p.handleMouseClickFunc(g_grab, g_mx, g_my, xplm_MouseDrag, g_grab->p.refcon);
    else if (Win* w = under(g_mx, g_my)) w->p.handleCursorFunc(w, g_mx, g_my, w->p.refcon);
    if (cfg.paint) for (int y = 0; y < H; ++y)  // something like a night sky and ground behind the windows
        for (int x = 0; x < W; ++x) {
            uint8_t* p = &g_fb[((size_t)y * W + x) * 4];
            const int g = y < H / 2 ? 40 + 50 * y / H : 90;
            p[0] = (uint8_t)(g * 7 / 10); p[1] = (uint8_t)(g * 8 / 10); p[2] = (uint8_t)g; p[3] = 255;
            if (cfg.flat >= 0) { p[0] = (uint8_t)(cfg.flat >> 16); p[1] = (uint8_t)(cfg.flat >> 8); p[2] = (uint8_t)cfg.flat; }
        }
    const std::vector<Win*> order = g_wins;
    for (Win* w : order) {
        if (!w->p.visible || never_draw) continue;
        g_now = w;
        if (w->content == ui::kContentPanelGraphics) {
            g_drawing = kPanel;
            w->p.drawWindowFunc(w, w->p.refcon);
            if (g_xf.size() != 1) { bad("TransformPush without pop"); g_xf.resize(1); }
        } else if (g_gl) {
            g_drawing = kGl;
            XPLMBindTexture2d(g_screen_tex, 0);
            if (cfg.paint) gl_copy(true);
            gl_ready();
            w->p.drawWindowFunc(w, w->p.refcon);
            ui::gl::Disable(ui::gl::SCISSOR_TEST);
            if (const unsigned e = ui::gl::GetError()) { char b[64]; std::snprintf(b, sizeof b, "OpenGL error 0x%X", e); bad(b); }
            if (cfg.paint) gl_copy(false);
        }
        g_drawing = kNone;
        g_now = nullptr;
    }
}
struct Cmd { std::string name; XPLMCommandCallback_f f = nullptr; void* ref = nullptr; };
std::vector<Cmd*> g_cmds;
bool command(const char* name) {
    for (Cmd* c : g_cmds)
        if (c->name == name && c->f) { c->f((XPLMCommandRef)c, xplm_CommandBegin, c->ref); c->f((XPLMCommandRef)c, xplm_CommandEnd, c->ref); return true; }
    return false;
}
struct Ref { double v = 0; XPLMGetDataf_f get = nullptr; void* ctx = nullptr; };
std::map<std::string, Ref> g_refs;
void set(const char* n, double v) { g_refs[n].v = v; }
void key(char c, int vk, int flags) {
    if (!g_focus) { ++sim_keys; return; }
    Win* w = g_focus;
    w->p.handleKeyFunc(w, c, flags | xplm_DownFlag, (char)vk, w->p.refcon, 0);
    if (g_focus) g_focus->p.handleKeyFunc(g_focus, c, flags | xplm_UpFlag, (char)vk, g_focus->p.refcon, 0);
}
void focus_sim() { Win* w = g_focus; g_focus = nullptr; if (w) w->p.handleKeyFunc(nullptr, 0, 0, 0, w->p.refcon, 1); }
bool keyboard_taken() { return g_focus != nullptr; }
bool drawing_window(Geo& g) {
    if (!g_now) return false;
    g = {g_now->p.left, g_now->p.top, g_now->p.right, g_now->p.bottom, g_now->mode == xplm_WindowVR, g_now->mode == xplm_WindowPopOut};
    return true;
}
std::string menu_names() { std::string s; for (Item& i : g_items) s += i.name + "\n"; return s; }
bool menu(const char* item) {
    for (Item& i : g_items)
        if (i.name == item) { i.f(i.mref, i.ref); return true; }
    return false;
}
std::vector<uint8_t> shot(int& w, int& h) { w = W; h = H; return g_fb; }
int windows_visible() { return (int)std::count_if(g_wins.begin(), g_wins.end(), [](Win* w) { return w->p.visible; }); }
int live_textures() { return (int)g_tex.size(); }
}  // namespace fake

using namespace fake;

// ---- the X-Plane calls ---------------------------------------------------------------------------------
void XPLMDebugString(const char* s) { fake::here("XPLMDebugString"); fake::log_text += s; if (cfg.echo) std::fputs(s, stdout); }
void XPLMGetVersions(int* xp, int* sdk, XPLMHostApplicationID* host) { fake::here("XPLMGetVersions"); *xp = 12441; *sdk = cfg.sdk; *host = xplm_Host_XPlane; }
void XPLMGetSystemPath(char* p) { fake::here("XPLMGetSystemPath"); std::strcpy(p, cfg.system_path.c_str()); }
void XPLMEnableFeature(const char*, int) { fake::here("XPLMEnableFeature");}
void* XPLMFindSymbol(const char* n) { fake::here("XPLMFindSymbol");
    if (!cfg.panel_graphics) return nullptr;
    static const std::map<std::string, void*> k = {
        {"XPLMTransformPush", (void*)push}, {"XPLMTransformPop", (void*)pop}, {"XPLMTransformTranslate", (void*)translate}, {"XPLMTransformScale", (void*)scale},
        {"XPLMCreateTexture", (void*)tex_make}, {"XPLMDestroyTexture", (void*)tex_drop}, {"XPLMDrawCalls", (void*)draw}};
    auto it = k.find(n);
    return it == k.end() ? nullptr : it->second;
}
XPLMPluginID XPLMGetMyID(void) { fake::here("XPLMGetMyID"); return 1; }
void XPLMGetPluginInfo(XPLMPluginID, char* name, char* path, char*, char*) { fake::here("XPLMGetPluginInfo");
    if (name) std::strcpy(name, "test");
    if (path) std::strcpy(path, cfg.plugin_path.c_str());
}

enum { kScale = 1, kBuild, kMv, kPr, kVp };
XPLMDataRef XPLMFindDataRef(const char* n) { fake::here("XPLMFindDataRef");
    static const std::map<std::string, intptr_t> k = {{"sim/graphics/misc/user_interface_scale", kScale}, {"sim/version/xplane_internal_version", kBuild},
        {"sim/graphics/view/modelview_matrix", kMv}, {"sim/graphics/view/projection_matrix", kPr}, {"sim/graphics/view/viewport", kVp}};
    auto it = k.find(n);
    if (it != k.end()) return (XPLMDataRef)it->second;
    if (!std::strncmp(n, "sim/private/", 12)) bad("a private setting of X-Plane is asked for: official ones only");
    return (XPLMDataRef)&g_refs[n];  // map entries never move
}
double XPLMGetDatad(XPLMDataRef r) { fake::here("XPLMGetDatad");
    if ((intptr_t)r == kScale) return cfg.scale;
    if ((intptr_t)r == kBuild) return cfg.build;
    if ((intptr_t)r < 16) return 0;
    Ref& f = *(Ref*)r;
    return f.get ? f.get(f.ctx) : f.v;
}
float XPLMGetDataf(XPLMDataRef r) { fake::here("XPLMGetDataf"); return (float)XPLMGetDatad(r); }
int XPLMGetDatai(XPLMDataRef r) { fake::here("XPLMGetDatai"); return (int)XPLMGetDatad(r); }
void XPLMSetDataf(XPLMDataRef r, float v) { fake::here("XPLMSetDataf"); ((Ref*)r)->v = v; }
int XPLMCanWriteDataRef(XPLMDataRef r) { fake::here("XPLMCanWriteDataRef"); return (intptr_t)r >= 16 && !((Ref*)r)->get; }
XPLMDataRef XPLMRegisterDataAccessor(const char* n, XPLMDataTypeID, int, XPLMGetDatai_f, XPLMSetDatai_f, XPLMGetDataf_f g, XPLMSetDataf_f, XPLMGetDatad_f, XPLMSetDatad_f, XPLMGetDatavi_f, XPLMSetDatavi_f,
                                     XPLMGetDatavf_f, XPLMSetDatavf_f, XPLMGetDatab_f, XPLMSetDatab_f, void* c, void*) {
    g_refs[n].get = g; g_refs[n].ctx = c;
    return (XPLMDataRef)&g_refs[n];
}
void XPLMUnregisterDataAccessor(XPLMDataRef r) { fake::here("XPLMUnregisterDataAccessor"); ((Ref*)r)->get = nullptr; }
int XPLMGetDatavf(XPLMDataRef r, float* o, int, int n) { fake::here("XPLMGetDatavf");
    const float s = cfg.gl_flipped ? -1.0f : 1.0f;
    const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, pr[16] = {2.0f / cfg.w, 0, 0, 0, 0, s * 2.0f / cfg.h, 0, 0, 0, 0, -1, 0, -1, -s, 0, 1};
    std::memcpy(o, (intptr_t)r == kMv ? id : pr, sizeof(float) * n);
    return n;
}
int XPLMGetDatavi(XPLMDataRef, int* o, int, int n) { fake::here("XPLMGetDatavi"); const int v[4] = {0, 0, W, H}; std::memcpy(o, v, sizeof(int) * n); return n; }

XPLMWindowID XPLMCreateWindowEx(XPLMCreateWindow_t* p) { fake::here("XPLMCreateWindowEx");
    if (refuse_windows) return nullptr;
    Win* w = new Win;
    if (p->structSize == (int)sizeof(ui::CreateWindow440) && cfg.sdk >= 440) w->content = ((ui::CreateWindow440*)p)->content_type;
    else if (p->structSize != (int)sizeof(XPLMCreateWindow_t)) { bad("XPLMCreateWindowEx: wrong structSize"); delete w; return nullptr; }
    w->p = *p;
    g_wins.push_back(w);
    return w;
}
void XPLMDestroyWindow(XPLMWindowID id) { fake::here("XPLMDestroyWindow"); g_wins.erase(std::remove(g_wins.begin(), g_wins.end(), (Win*)id), g_wins.end()); if (g_grab == id) g_grab = nullptr; if (g_focus == id) g_focus = nullptr; delete (Win*)id; }
void XPLMSetWindowTitle(XPLMWindowID, const char*) { fake::here("XPLMSetWindowTitle");}
void XPLMSetWindowPositioningMode(XPLMWindowID id, XPLMWindowPositioningMode m, int) { fake::here("XPLMSetWindowPositioningMode"); ((Win*)id)->mode = m; }
void XPLMGetWindowGeometry(XPLMWindowID id, int* l, int* t, int* r, int* b) { fake::here("XPLMGetWindowGeometry"); auto& p = ((Win*)id)->p; *l = p.left; *t = p.top; *r = p.right; *b = p.bottom; }
void XPLMSetWindowGeometry(XPLMWindowID id, int l, int t, int r, int b) { fake::here("XPLMSetWindowGeometry"); auto& p = ((Win*)id)->p; p.left = l; p.top = t; p.right = r; p.bottom = b; }
int XPLMGetWindowIsVisible(XPLMWindowID id) { fake::here("XPLMGetWindowIsVisible"); return ((Win*)id)->p.visible; }
void XPLMSetWindowIsVisible(XPLMWindowID id, int v) { fake::here("XPLMSetWindowIsVisible"); ((Win*)id)->p.visible = v; }
int XPLMWindowIsInVR(XPLMWindowID id) { fake::here("XPLMWindowIsInVR"); return ((Win*)id)->mode == xplm_WindowVR; }
int XPLMWindowIsPoppedOut(XPLMWindowID id) { fake::here("XPLMWindowIsPoppedOut"); return ((Win*)id)->mode == xplm_WindowPopOut; }
void XPLMGetWindowGeometryOS(XPLMWindowID id, int* l, int* t, int* r, int* b) { fake::here("XPLMGetWindowGeometryOS"); if (!XPLMWindowIsPoppedOut(id)) bad("GeometryOS of a window that is not popped out"); XPLMGetWindowGeometry(id, l, t, r, b); }
void XPLMSetWindowGeometryOS(XPLMWindowID id, int l, int t, int r, int b) { fake::here("XPLMSetWindowGeometryOS"); if (!XPLMWindowIsPoppedOut(id)) bad("GeometryOS of a window that is not popped out"); XPLMSetWindowGeometry(id, l, t, r, b); }
void XPLMSetWindowGeometryVR(XPLMWindowID id, int w, int h) { fake::here("XPLMSetWindowGeometryVR"); if (!XPLMWindowIsInVR(id)) bad("GeometryVR of a window that is not in VR"); auto& p = ((Win*)id)->p; p.right = p.left + w; p.bottom = p.top - h; }
void XPLMSetWindowResizingLimits(XPLMWindowID, int a, int b, int c, int d) { fake::here("XPLMSetWindowResizingLimits"); if (a > c || b > d) bad("resizing limits"); }
void XPLMTakeKeyboardFocus(XPLMWindowID id) { fake::here("XPLMTakeKeyboardFocus"); if (g_focus == id) return; Win* old = g_focus; g_focus = (Win*)id; if (old) old->p.handleKeyFunc(id, 0, 0, 0, old->p.refcon, 1); }
int XPLMHasKeyboardFocus(XPLMWindowID id) { fake::here("XPLMHasKeyboardFocus"); return g_focus == id; }
void XPLMGetAllMonitorBoundsGlobal(XPLMReceiveMonitorBoundsGlobal_f f, void* r) { fake::here("XPLMGetAllMonitorBoundsGlobal"); for (size_t i = 0; i < cfg.monitors.size(); ++i) { const auto& m = cfg.monitors[i]; f((int)i, m[0], m[1], m[2], m[3], r); } }
void XPLMBringWindowToFront(XPLMWindowID id) { fake::here("XPLMBringWindowToFront"); auto it = std::find(g_wins.begin(), g_wins.end(), (Win*)id); if (it != g_wins.end()) std::rotate(it, it + 1, g_wins.end()); }
void XPLMGetScreenBoundsGlobal(int* l, int* t, int* r, int* b) { fake::here("XPLMGetScreenBoundsGlobal"); *l = 0; *b = 0; *r = cfg.w; *t = cfg.h; }
void XPLMGetMouseLocationGlobal(int* x, int* y) { fake::here("XPLMGetMouseLocationGlobal"); *x = g_mx; *y = g_my; }

int XPLMGetCycleNumber(void) { fake::here("XPLMGetCycleNumber"); return g_cycle; }
XPLMFlightLoopID XPLMCreateFlightLoop(XPLMCreateFlightLoop_t* p) { fake::here("XPLMCreateFlightLoop"); g_loops.push_back(new Loop{*p}); return g_loops.back(); }
void XPLMDestroyFlightLoop(XPLMFlightLoopID id) { fake::here("XPLMDestroyFlightLoop"); g_loops.erase(std::remove(g_loops.begin(), g_loops.end(), (Loop*)id), g_loops.end()); delete (Loop*)id; }
void XPLMScheduleFlightLoop(XPLMFlightLoopID id, float t, int) { fake::here("XPLMScheduleFlightLoop"); ((Loop*)id)->on = t != 0; }

XPLMMenuID XPLMFindPluginsMenu(void) { fake::here("XPLMFindPluginsMenu"); return (XPLMMenuID)1; }
XPLMMenuID XPLMCreateMenu(const char*, XPLMMenuID, int, XPLMMenuHandler_f h, void*) { fake::here("XPLMCreateMenu"); g_handler = h; return (XPLMMenuID)2; }
int XPLMAppendMenuItem(XPLMMenuID m, const char* n, void* ref, int) { fake::here("XPLMAppendMenuItem"); if (m == (XPLMMenuID)2) g_items.push_back({g_handler, nullptr, ref, n}); return 0; }
void XPLMAppendMenuSeparator(XPLMMenuID) { fake::here("XPLMAppendMenuSeparator");}
void XPLMCheckMenuItem(XPLMMenuID, int, XPLMMenuCheck) { fake::here("XPLMCheckMenuItem");}
void XPLMSetMenuItemName(XPLMMenuID, int, const char* n, int) { fake::here("XPLMSetMenuItemName"); g_items.push_back({g_handler, nullptr, nullptr, n}); }
XPLMCommandRef XPLMFindCommand(const char* n) { fake::here("XPLMFindCommand"); for (Cmd* c : g_cmds) if (c->name == n) return (XPLMCommandRef)c; g_cmds.push_back(new Cmd{n}); return (XPLMCommandRef)g_cmds.back(); }
XPLMCommandRef XPLMCreateCommand(const char* n, const char*) { fake::here("XPLMCreateCommand"); return XPLMFindCommand(n); }
void XPLMRegisterCommandHandler(XPLMCommandRef c, XPLMCommandCallback_f f, int, void* r) { fake::here("XPLMRegisterCommandHandler"); ((Cmd*)c)->f = f; ((Cmd*)c)->ref = r; }
void XPLMUnregisterCommandHandler(XPLMCommandRef c, XPLMCommandCallback_f, int, void*) { fake::here("XPLMUnregisterCommandHandler"); ((Cmd*)c)->f = nullptr; }
void XPLMCommandOnce(XPLMCommandRef) { fake::here("XPLMCommandOnce");}
void XPLMControlCamera(XPLMCameraControlDuration, XPLMCameraControl_f, void*) { fake::here("XPLMControlCamera");}
void XPLMDontControlCamera(void) { fake::here("XPLMDontControlCamera");}
void XPLMReadCameraPosition(XPLMCameraPosition_t* p) { fake::here("XPLMReadCameraPosition");
    static std::map<const char*, XPLMDataRef> refs;  // (looked up once: tests count the memory a frame takes)
    auto v = [](const char* name) { XPLMDataRef& r = refs[name]; if (!r) r = XPLMFindDataRef(name); return XPLMGetDataf(r); };
    *p = XPLMCameraPosition_t{};
    p->x = v("sim/graphics/view/view_x"); p->y = v("sim/graphics/view/view_y"); p->z = v("sim/graphics/view/view_z");
    p->heading = v("sim/graphics/view/view_heading"); p->pitch = v("sim/graphics/view/view_pitch"); p->roll = v("sim/graphics/view/view_roll");
    p->zoom = 1;
}
namespace {
struct Cond { int ref; bool hide; float a, b; };           // ANIM_hide / ANIM_show on one of Obj::refs
struct ObjBlock { int parent; std::vector<Cond> cond; };   // ANIM_begin .. ANIM_end; block 0 is the file itself
struct Obj { std::vector<ObjBlock> blocks{{-1, {}}}; std::vector<std::string> refs; std::vector<ObjLight> lights; std::vector<int> block; };
struct Inst { Placed p{}; int n = 0; double hdg = 0, pitch = 0, roll = 0; std::vector<std::string> refs; size_t id = [] { static size_t made = 0; return ++made; }(); };
struct Load { XPLMObjectLoaded_f f; void* r; int due; XPLMObjectRef o; };
std::deque<Load> g_loads;
std::set<Inst*> g_insts;
std::set<Obj*> g_objs;
Obj* read_obj(const char* path) {
    Obj* o = new Obj;
    g_objs.insert(o);
    ++calls.load;
    if (!cfg.read_objects) return o;
    const auto t0 = std::chrono::steady_clock::now();
    std::string s;
    // The file's name in the plugin's own folder: a test may keep that folder outside X-Plane's.
    const std::string rel = path, dir = cfg.plugin_path.substr(0, cfg.plugin_path.find_last_of("/\\")) + "/..";
    if (std::FILE* f = std::fopen((dir + rel.substr(std::min(rel.size(), rel.find("/generated/")))).c_str(), "rb")) {
        std::fseek(f, 0, SEEK_END); s.resize((size_t)std::ftell(f)); std::fseek(f, 0, SEEK_SET);
        s.resize(std::fread(&s[0], 1, s.size(), f)); std::fclose(f);
    } else {
        std::printf("no such file: %s\n", path);
        bad("an object that is loaded does not exist");
    }
    int now = 0;
    for (size_t i = 0; i < s.size();) {
        size_t e = s.find('\n', i);
        if (e == std::string::npos) e = s.size();
        const char* p = s.c_str() + i;
        if (!std::strncmp(p, "LIGHT_PARAM spot_params_bb_pm ", 30)) {
            char* q = (char*)p + 30;
            float v[7];
            for (float& x : v) x = std::strtof(q, &q);
            o->lights.push_back({v[0], v[1], v[2], v[6], (uint8_t)std::lround(v[3] * 255), (uint8_t)std::lround(v[4] * 255), (uint8_t)std::lround(v[5] * 255)});
            o->block.push_back(now);
        } else if (!std::strncmp(p, "ANIM_begin", 10)) { o->blocks.push_back({now, {}}); now = (int)o->blocks.size() - 1; }
        else if (!std::strncmp(p, "ANIM_end", 8)) { if (!now) bad("ANIM_end without a begin"); else now = o->blocks[now].parent; }
        else if (!std::strncmp(p, "ANIM_hide ", 10) || !std::strncmp(p, "ANIM_show ", 10)) {
            float a = 0, b = 0;
            char name[128] = "";
            std::sscanf(p + 10, "%f %f %127s", &a, &b, name);
            size_t k = std::find(o->refs.begin(), o->refs.end(), name) - o->refs.begin();
            if (k == o->refs.size()) o->refs.push_back(name);
            o->blocks[now].cond.push_back({(int)k, p[5] == 'h', a, b});
        }
        i = e + 1;
    }
    if (now) bad("ANIM_begin without an end");
    read_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return o;
}
}  // namespace
fake::ObjCalls fake::calls{};
double fake::read_ms = 0;
size_t fake::objects_loaded(size_t* lights) {
    if (lights) { *lights = 0; for (const Obj* o : g_objs) *lights += o->lights.size(); }
    return g_objs.size();
}
float* fake::values(void* instance, size_t& id) { Inst* i = (Inst*)instance; id = i->id; return i->p.value; }
void fake::each_light(void (*f)(const LightCall&, void*), void* ref, std::vector<DrawnInstance>* list) {
    std::vector<const char*> by;  // per block: what hides it
    for (const Inst* i : g_insts) {
        const Obj& o = *(const Obj*)i->p.obj;
        std::vector<float> v;
        for (const std::string& r : o.refs) {
            const size_t k = std::find(i->refs.begin(), i->refs.end(), r) - i->refs.begin();
            v.push_back(k < i->refs.size() && k < 8 ? i->p.value[k] : (float)XPLMGetDatad(XPLMFindDataRef(r.c_str())));
        }
        by.assign(o.blocks.size(), nullptr);
        for (size_t b = 0; b < o.blocks.size(); ++b) {
            if (o.blocks[b].parent >= 0) by[b] = by[o.blocks[b].parent];
            const char* own = nullptr;
            for (const Cond& c : o.blocks[b].cond) if (v[c.ref] >= c.a && v[c.ref] <= c.b) own = c.hide ? o.refs[c.ref].c_str() : nullptr;
            if (!by[b]) by[b] = own;
        }
        const lg::geo::Mat3 R = lg::orient::compose({i->hdg, i->pitch, i->roll});
        DrawnInstance d{i->p.x, i->p.y, i->p.z, &o.lights, 0, 0, o.blocks.size() - 1};
        for (size_t k = 0; k < o.lights.size(); ++k) {
            const ObjLight& l = o.lights[k];
            const char* hidden_by = by[o.block[k]];
            ++(hidden_by ? d.hidden : d.shown);
            if (f) f({i, i->p.x + lg::orient::at(R, 0, 0) * l.x + lg::orient::at(R, 0, 1) * l.y + lg::orient::at(R, 0, 2) * l.z, i->p.y + lg::orient::at(R, 1, 0) * l.x + lg::orient::at(R, 1, 1) * l.y + lg::orient::at(R, 1, 2) * l.z,
                     i->p.z + lg::orient::at(R, 2, 0) * l.x + lg::orient::at(R, 2, 1) * l.y + lg::orient::at(R, 2, 2) * l.z, l.cd, l.r, l.g, l.b, hidden_by}, ref);
        }
        if (list) list->push_back(d);
    }
}
const Placed& fake::placed(const void* i) { return ((const Inst*)i)->p; }
XPLMInstanceRef XPLMCreateInstance(XPLMObjectRef o, const char** refs) { fake::here("XPLMCreateInstance");
    if (!g_objs.count((Obj*)o)) bad("an instance of an object that is not loaded");
    ++instances; ++calls.create;
    static int blocked = -1;  // the first of a frame waits, the others go through: so it was in every slow frame of a real flight
    if (cfg.create_blocks_ms > 0 && blocked != g_cycle) blocked = g_cycle, std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(cfg.create_blocks_ms));
    if (cfg.create_us > 0) for (const auto t = std::chrono::steady_clock::now(); std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() < cfg.create_us;) {}
    Inst* i = new Inst;
    i->p.obj = o;
    while (refs[i->n]) i->refs.push_back(refs[i->n++]);
    g_insts.insert(i);
    return (XPLMInstanceRef)i;
}
void XPLMDestroyInstance(XPLMInstanceRef i) { fake::here("XPLMDestroyInstance"); --instances; ++calls.destroy; if (!g_insts.erase((Inst*)i)) bad("an instance destroyed twice"); else delete (Inst*)i; }
void XPLMInstanceSetAutoShift(XPLMInstanceRef) { fake::here("XPLMInstanceSetAutoShift");}
void XPLMInstanceSetPositionDouble(XPLMInstanceRef r, const XPLMDrawInfoDouble_t* p, const float* v) { fake::here("XPLMInstanceSetPositionDouble");
    Inst& i = *(Inst*)r;
    i.p.x = p->x; i.p.y = p->y; i.p.z = p->z; i.hdg = p->heading; i.pitch = p->pitch; i.roll = p->roll;
    for (int k = 0; k < i.n && k < 8; ++k) i.p.value[k] = v[k];
    ++placements;
}
XPLMObjectRef XPLMLoadObject(const char* path) { fake::here("XPLMLoadObject"); return (XPLMObjectRef)read_obj(path); }
void (*fake::load_asked)(const void*, void*) = nullptr;
void XPLMLoadObjectAsync(const char* path, XPLMObjectLoaded_f f, void* r) { fake::here("XPLMLoadObjectAsync");
    const XPLMObjectRef o = (XPLMObjectRef)read_obj(path);
    if (fake::load_asked) fake::load_asked(o, r);
    if (cfg.load_frames > 0) g_loads.push_back({f, r, g_cycle + cfg.load_frames, o}); else f(o, r);
}
void fake::finish_loads() { for (int n = 0; n < cfg.loads_a_frame && !g_loads.empty() && g_loads.front().due <= g_cycle; ++n) { const Load l = g_loads.front(); g_loads.pop_front(); l.f(l.o, l.r); } }
void XPLMUnloadObject(XPLMObjectRef o) { fake::here("XPLMUnloadObject");
    ++calls.unload;
    for (const Inst* i : g_insts) if (i->p.obj == o) { bad("an object unloaded while it is shown"); break; }
    if (!g_objs.erase((Obj*)o)) bad("an object unloaded twice"); else delete (Obj*)o;
}
XPLMProbeRef XPLMCreateProbe(XPLMProbeType) { fake::here("XPLMCreateProbe"); return (XPLMProbeRef)1; }
void XPLMDestroyProbe(XPLMProbeRef) { fake::here("XPLMDestroyProbe");}
XPLMProbeResult XPLMProbeTerrainXYZ(XPLMProbeRef, float, float, float, XPLMProbeInfo_t*) { fake::here("XPLMProbeTerrainXYZ"); return xplm_ProbeMissed; }
// A flat world around 52 N 4 E, or a round one as X-Plane has it: x east, y up, z south at the origin.
namespace { struct Round { lg::geo::Vec3 o, e, n, u; Round() { lg::geo::enu_axes(cfg.lat0, cfg.lon0, e, n, u); o = lg::geo::to_ecef(cfg.lat0, cfg.lon0, 0); } }; const Round& round_world() { static const Round r; return r; } bool is_round() { return cfg.lat0 != 0 || cfg.lon0 != 0; } }
void XPLMLocalToWorld(double x, double y, double z, double* la, double* lo, double* al) { fake::here("XPLMLocalToWorld");
    if (is_round()) { const Round& r = round_world(); lg::geo::from_ecef(r.o + r.e * x + r.u * y + r.n * -z, *la, *lo, *al); return; }
    *la = 52.3 - z / 111000; *lo = 4.7 + x / 68000; *al = y;
}
void XPLMWorldToLocal(double la, double lo, double al, double* x, double* y, double* z) { fake::here("XPLMWorldToLocal");
    if (is_round()) { const Round& r = round_world(); const lg::geo::Vec3 d = lg::geo::to_ecef(la, lo, al) - r.o; *x = d.dot(r.e); *y = d.dot(r.u); *z = -d.dot(r.n); return; }
    *z = (52.3 - la) * 111000; *x = (lo - 4.7) * 68000; *y = al;
}
void XPLMPlaceUserAtLocation(double, double, float, float, float) { fake::here("XPLMPlaceUserAtLocation");}
void XPLMDrawTranslucentDarkBox(int, int, int, int) { fake::here("XPLMDrawTranslucentDarkBox"); if (g_drawing == kPanel) bad("dark box in a Panel Graphics window"); }
void XPLMGetFontDimensions(XPLMFontID, int* w, int* h, int* d) { fake::here("XPLMGetFontDimensions"); if (w) *w = 7; if (h) *h = 12; if (d) *d = 0; }
float XPLMMeasureString(XPLMFontID, const char*, int n) { fake::here("XPLMMeasureString"); return n * 7.0f; }

void XPLMDestroyMenu(XPLMMenuID) { fake::here("XPLMDestroyMenu"); g_items.clear(); }

void XPLMDrawString(float*, int, int, const char*, int*, XPLMFontID) { fake::here("XPLMDrawString"); if (g_drawing == kPanel) bad("XPLMDrawString in a Panel Graphics window"); }
void XPLMSetGraphicsState(int, int tex, int, int, int blend, int depth, int) { fake::here("XPLMSetGraphicsState");
    if (g_drawing == kPanel) { bad("XPLMSetGraphicsState in a Panel Graphics window"); return; }
    if (!g_gl) return;
    using namespace ui::gl;
    if (tex) Enable(TEXTURE_2D); else Disable(TEXTURE_2D);
    if (blend) Enable(BLEND); else Disable(BLEND);
    if (depth) Enable(DEPTH_TEST); else Disable(DEPTH_TEST);
    if (BlendFuncSeparate) BlendFuncSeparate(SRC_ALPHA, ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA);
}
#if defined(_WIN32)
void XPLMGenerateTextureNumbers(int* id, int n) { fake::here("XPLMGenerateTextureNumbers"); ((void(__stdcall*)(int, int*))(void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glGenTextures"))(n, id); }
void XPLMBindTexture2d(int id, int) { fake::here("XPLMBindTexture2d"); ((void(__stdcall*)(unsigned, int))(void*)GetProcAddress(GetModuleHandleA("opengl32.dll"), "glBindTexture"))(0x0DE1, id); }
#else
void XPLMGenerateTextureNumbers(int* id, int n) { fake::here("XPLMGenerateTextureNumbers"); for (int i = 0; i < n; ++i) id[i] = i + 1; }
void XPLMBindTexture2d(int, int) { fake::here("XPLMBindTexture2d");}
#endif

// Widgets: remembered, not drawn.
namespace {
struct Wid { int l, t, r, b, visible; std::string text; std::map<int, intptr_t> prop; Wid* parent; std::vector<Wid*> kids; };
Wid* wid(int l, int t, int r, int b, int vis, const char* d, XPWidgetID parent) {
    ++widgets_made;
    widget_texts += std::string(d) + "\n";
    Wid* w = new Wid{l, t, r, b, vis, d, {}, (Wid*)parent, {}};
    if (parent) ((Wid*)parent)->kids.push_back(w);
    return w;
}
}  // namespace
XPWidgetID XPCreateWidget(int l, int t, int r, int b, int v, const char* d, int, XPWidgetID p, XPWidgetClass) { fake::here("XPCreateWidget"); return wid(l, t, r, b, v, d, p); }
XPWidgetID XPCreateCustomWidget(int l, int t, int r, int b, int v, const char* d, int, XPWidgetID p, XPWidgetFunc_t) { fake::here("XPCreateCustomWidget"); return wid(l, t, r, b, v, d, p); }
void XPDestroyWidget(XPWidgetID, int) { fake::here("XPDestroyWidget");}
void XPAddWidgetCallback(XPWidgetID, XPWidgetFunc_t) { fake::here("XPAddWidgetCallback");}
void XPSetWidgetProperty(XPWidgetID w, XPWidgetPropertyID p, intptr_t v) { fake::here("XPSetWidgetProperty"); ((Wid*)w)->prop[p] = v; }
intptr_t XPGetWidgetProperty(XPWidgetID w, XPWidgetPropertyID p, int*) { fake::here("XPGetWidgetProperty"); return ((Wid*)w)->prop[p]; }
void XPSetWidgetDescriptor(XPWidgetID w, const char* d) { fake::here("XPSetWidgetDescriptor"); ((Wid*)w)->text = d; }
int XPGetWidgetDescriptor(XPWidgetID w, char* d, int n) { fake::here("XPGetWidgetDescriptor"); std::snprintf(d, n, "%s", ((Wid*)w)->text.c_str()); return (int)std::strlen(d); }
void XPGetWidgetGeometry(XPWidgetID id, int* l, int* t, int* r, int* b) { fake::here("XPGetWidgetGeometry"); Wid* w = (Wid*)id; if (l) *l = w->l; if (t) *t = w->t; if (r) *r = w->r; if (b) *b = w->b; }
void XPSetWidgetGeometry(XPWidgetID id, int l, int t, int r, int b) { fake::here("XPSetWidgetGeometry"); Wid* w = (Wid*)id; w->l = l; w->t = t; w->r = r; w->b = b; }
int XPCountChildWidgets(XPWidgetID w) { fake::here("XPCountChildWidgets"); return (int)((Wid*)w)->kids.size(); }
XPWidgetID XPGetNthChildWidget(XPWidgetID w, int i) { fake::here("XPGetNthChildWidget"); return ((Wid*)w)->kids[i]; }
int XPIsWidgetVisible(XPWidgetID w) { fake::here("XPIsWidgetVisible"); return ((Wid*)w)->visible; }
void XPBringRootWidgetToFront(XPWidgetID) { fake::here("XPBringRootWidgetToFront");}
void XPShowWidget(XPWidgetID w) { fake::here("XPShowWidget"); ((Wid*)w)->visible = 1; }
void XPHideWidget(XPWidgetID w) { fake::here("XPHideWidget"); ((Wid*)w)->visible = 0; }
