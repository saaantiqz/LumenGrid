// LumenGrid checkpoint-1 spike: draw 100,000 test lamps over Los Angeles in xplm_Phase_Modern3D
// and measure main-thread cost, GPU cost, depth/fog/exposure behaviour.
// Built and optimized by Claude. All code original.
//
// Menu: Plugins > LumenGrid Spike. Everything is OFF until "Draw test points" is chosen.
// Datarefs (writable for live tuning): lumengrid/spike/*  -- see register_datarefs().

#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMMenus.h>
#include <XPLMPlanes.h>
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMScenery.h>
#include <XPLMUtilities.h>

#include "common/geo.h"
#include "common/gl_loader.h"
#include "common/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace lg;
using namespace lg::gl;
using geo::Vec3;

namespace {

// ---------------------------------------------------------------------------------------------
// Test layout: a 20 x 20 km "street grid" centred on Inglewood (east of KLAX).
// Streets every 200 m both ways, lamps every 40 m along each street -> 100,000 lamps.
constexpr double kCenterLat = 33.95, kCenterLon = -118.33;
constexpr double kRegion = 20000.0, kStreetGap = 200.0, kLampGap = 40.0;
constexpr double kLampHeight = 8.0;

struct LatLon { double lat, lon; };

std::vector<LatLon> g_plan;   // all planned lamps
std::vector<float> g_xyz;     // probed lamps: xyz relative to g_anchor (ECEF, metres)
size_t g_uploaded = 0;        // floats already on the GPU / 3
Vec3 g_anchor;                // ECEF of grid centre at h=0
double g_probe_ms_total = 0;  // time spent probing terrain (main thread)

// ---- live-tunable settings (exposed as datarefs) ----
int g_enabled = 0;
int g_log_stats = 1;
float g_intensity_cd = 14500.0f;  // same peak as X-Plane's LPS_street_light billboard, for A/B comparison
float g_radiance_scale = 1.0f;    // framebuffer units per cd/m^2: THE unknown this spike measures
float g_min_px = 2.0f;            // sprite diameter in pixels
float g_ext_override = -1.0f;     // <0: Koschmieder from visibility; else extinction 1/m
float g_color[3] = {1.0f, 0.50f, 0.14f};  // ~2,050 K HPS, linear RGB (to be replaced by measured SPD->RGB)

// ---- X-Plane datarefs (found once) ----
XPLMDataRef dr_mv, dr_proj, dr_viewport, dr_rev_z, dr_render_type, dr_view_x, dr_view_y, dr_view_z, dr_vis,
    dr_fov, dr_hdr, dr_frame_period, dr_zulu, dr_paused;

// ---- GL objects ----
bool g_gl_ready = false, g_gl_failed = false;
GLuint g_prog = 0, g_vao = 0, g_vbo = 0;
GLint u_mvp, u_cam, u_px, u_omega_px, u_intensity, u_scale, u_ext, u_min_px, u_color;
GLuint g_q[4] = {};
bool g_q_pending[4] = {};
int g_q_idx = 0;

// ---- stats ----
struct Sample { float cpu_us, gpu_ms, frame_ms; int drawn; };
std::vector<Sample> g_win;           // current 5 s window
std::vector<std::string> g_csv;      // rows for dump
double g_last_gpu_ms = 0;
float g_stat_cpu_avg = 0, g_stat_cpu_p95 = 0, g_stat_cpu_max = 0, g_stat_gpu_avg = 0, g_stat_frame_avg = 0;
double g_cpu_accum_this_frame = 0;   // callback can run more than once per frame
int g_calls_this_frame = 0, g_drawn_this_frame = 0;
float g_affine_err_m = -1;           // max |affine - XPLMWorldToLocal| over test points
std::string g_dir;                   // plugin folder

XPLMProbeRef g_probe = nullptr;
XPLMFlightLoopID g_loop = nullptr;
XPLMMenuID g_menu = nullptr;
int g_mi_draw = 0, g_mi_log = 0;

double now_us() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}

// ---------------------------------------------------------------------------------------------
void build_plan() {
    Vec3 e, n, u;
    geo::enu_axes(kCenterLat, kCenterLon, e, n, u);
    g_anchor = geo::to_ecef(kCenterLat, kCenterLon, 0);
    const double h = kRegion / 2;
    g_plan.clear();
    auto add = [&](double x, double y) {
        double la, lo, hh;
        geo::from_ecef(g_anchor + e * x + n * y, la, lo, hh);
        g_plan.push_back({la, lo});
    };
    for (double y = -h; y < h; y += kStreetGap)        // east-west streets
        for (double x = -h; x < h; x += kLampGap) add(x, y);
    for (double x = -h + kStreetGap / 2; x < h; x += kStreetGap)  // north-south streets
        for (double y = -h; y < h; y += kLampGap) add(x, y);
    // Order nearest-first from the centre, so the visible core is ready first.
    std::sort(g_plan.begin(), g_plan.end(), [](const LatLon& a, const LatLon& b) {
        auto d = [](const LatLon& p) { double dy = p.lat - kCenterLat, dx = (p.lon - kCenterLon) * 0.83; return dx * dx + dy * dy; };
        return d(a) < d(b);
    });
    g_xyz.reserve(g_plan.size() * 3);
}

// Probe terrain for planned lamps within a fixed main-thread budget. Returns true when done.
bool probe_some(double budget_us) {
    if (g_xyz.size() / 3 >= g_plan.size()) return true;
    double t0 = now_us();
    XPLMProbeInfo_t info;
    info.structSize = sizeof info;
    while (g_xyz.size() / 3 < g_plan.size()) {
        const LatLon& p = g_plan[g_xyz.size() / 3];
        double x, y, z;
        XPLMWorldToLocal(p.lat, p.lon, 0, &x, &y, &z);
        if (XPLMProbeTerrainXYZ(g_probe, (float)x, (float)y, (float)z, &info) != xplm_ProbeHitTerrain) break;  // not loaded yet
        double la, lo, alt;
        XPLMLocalToWorld(info.locationX, info.locationY, info.locationZ, &la, &lo, &alt);
        Vec3 r = geo::to_ecef(p.lat, p.lon, alt + kLampHeight) - g_anchor;
        g_xyz.push_back((float)r.x);
        g_xyz.push_back((float)r.y);
        g_xyz.push_back((float)r.z);
        if (now_us() - t0 > budget_us) break;
    }
    g_probe_ms_total += (now_us() - t0) / 1000.0;
    return g_xyz.size() / 3 >= g_plan.size();
}

// Affine map ECEF(relative to anchor) -> X-Plane local OpenGL coordinates: local = L0 + M * rel.
// Built from 7 XPLMWorldToLocal calls (central differences over +-5 km). The error check
// tells us whether one affine map per ~20 km chunk is exact enough for camera-relative drawing.
struct Affine { geo::Mat3 M, Minv; Vec3 L0; bool ok = false; };

Vec3 w2l(const Vec3& ecef) {
    double la, lo, h, x, y, z;
    geo::from_ecef(ecef, la, lo, h);
    XPLMWorldToLocal(la, lo, h, &x, &y, &z);
    return {x, y, z};
}

Affine make_affine(bool check) {
    Affine a;
    a.L0 = w2l(g_anchor);
    const double s = 5000.0;
    const Vec3 ax[3] = {{s, 0, 0}, {0, s, 0}, {0, 0, s}};
    for (int k = 0; k < 3; ++k) {
        Vec3 d = (w2l(g_anchor + ax[k]) - w2l(g_anchor - ax[k])) * (1.0 / (2 * s));
        a.M.m[k][0] = d.x; a.M.m[k][1] = d.y; a.M.m[k][2] = d.z;
    }
    a.ok = a.M.inverse(a.Minv);
    if (check && a.ok) {
        Vec3 e, n, u;
        geo::enu_axes(kCenterLat, kCenterLon, e, n, u);
        double worst = 0;
        const double r = kRegion / 2;
        const double tests[][3] = {{r, r, 0}, {-r, r, 0}, {r, -r, 0}, {-r, -r, 0}, {0, 0, 1000}, {r, 0, 11000}, {0, -r, 500}, {r * 1.5, r * 1.5, 0}};
        for (auto& t : tests) {
            Vec3 rel = e * t[0] + n * t[1] + u * t[2];
            Vec3 exact = w2l(g_anchor + rel);
            Vec3 approx = a.L0 + a.M.apply(rel);
            worst = std::max(worst, (exact - approx).len());
        }
        g_affine_err_m = (float)worst;
    }
    return a;
}

// ---------------------------------------------------------------------------------------------
const char* kVS = R"(#version 330
layout(location = 0) in vec3 a_pos;      // per instance: lamp position relative to chunk anchor (m)
uniform mat4 u_mvp;                      // proj * modelview * (anchor frame -> local)
uniform vec3 u_cam;                      // camera in anchor frame
uniform vec2 u_px;                       // 2 / viewport size
uniform float u_omega_px;                // solid angle of one pixel (sr)
uniform float u_intensity;               // luminous intensity toward viewer (cd)
uniform float u_scale;                   // framebuffer units per cd/m^2
uniform float u_ext;                     // atmospheric extinction (1/m)
uniform float u_min_px;                  // sprite diameter (px)
uniform vec3 u_color;
out vec2 v_uv;
out vec3 v_rgb;
void main() {
    vec2 corner = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0);
    vec4 clip = u_mvp * vec4(a_pos, 1.0);
    float d = max(length(a_pos - u_cam), 1.0);
    float E = u_intensity / (d * d) * exp(-u_ext * d);   // illuminance at the eye (lux)
    float L = E / u_omega_px;                            // as if spread over one pixel (cd/m^2)
    float size = u_min_px;
    float kernel_area = 0.1945 * size * size;            // integral of exp(-4r^2) over the sprite, in px
    v_rgb = u_color * (L * u_scale / kernel_area);       // energy-conserving: total = one pixel at L
    v_uv = corner;
    clip.xy += corner * (0.5 * size) * u_px * clip.w;
    if (clip.w <= 0.0) clip = vec4(2.0, 2.0, 2.0, 1.0); // behind camera: outside clip volume
    gl_Position = clip;
}
)";

const char* kFS = R"(#version 330
in vec2 v_uv;
in vec3 v_rgb;
out vec4 o_color;
void main() {
    float w = exp(-4.0 * dot(v_uv, v_uv));
    o_color = vec4(v_rgb * w, 0.0);
}
)";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048];
        glGetShaderInfoLog(s, sizeof buf, nullptr, buf);
        log("spike: shader compile failed: %s", buf);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool init_gl() {
    const char* missing = nullptr;
    if (!gl::load(&missing)) {
        log("spike: OpenGL entry point missing: %s -> drawing disabled", missing);
        return false;
    }
    log("spike: GL_VERSION=%s | GL_RENDERER=%s | GLSL=%s", (const char*)glGetString(GL_VERSION),
        (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION));
    GLuint vs = compile(GL_VERTEX_SHADER, kVS), fs = compile(GL_FRAGMENT_SHADER, kFS);
    if (!vs || !fs) return false;
    g_prog = glCreateProgram();
    glAttachShader(g_prog, vs);
    glAttachShader(g_prog, fs);
    glLinkProgram(g_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[2048];
        glGetProgramInfoLog(g_prog, sizeof buf, nullptr, buf);
        log("spike: program link failed: %s", buf);
        return false;
    }
#define U(n) n = glGetUniformLocation(g_prog, #n)
    U(u_mvp); U(u_cam); U(u_px); U(u_omega_px); U(u_intensity); U(u_scale); U(u_ext); U(u_min_px); U(u_color);
#undef U
    glGenVertexArrays(1, &g_vao);
    glGenBuffers(1, &g_vbo);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(g_plan.size() * 3 * sizeof(float)), nullptr, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
    glVertexAttribDivisor(0, 1);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glGenQueries(4, g_q);
    g_uploaded = 0;
    log("spike: GL ready, reverse-Z=%d, HDR=%d", XPLMGetDatai(dr_rev_z), XPLMGetDatai(dr_hdr));
    return true;
}

void free_gl() {
    if (!g_gl_ready) return;
    glDeleteQueries(4, g_q);
    glDeleteBuffers(1, &g_vbo);
    glDeleteVertexArrays(1, &g_vao);
    glDeleteProgram(g_prog);
    g_prog = g_vao = g_vbo = 0;
    std::memset(g_q_pending, 0, sizeof g_q_pending);
    g_gl_ready = false;
}

void mul4(const double* a, const double* b, double* o) {  // column-major o = a*b
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k];
            o[c * 4 + r] = s;
        }
}

// Diagnostics: how often X-Plane calls us, and with which world_render_type.
int g_cb_calls = 0, g_cb_types[8] = {};
bool g_cb_first_logged = false;

int g_count_before3d = 0, g_count_2d = 0;
int count_cb(XPLMDrawingPhase, int, void* ref) {  // diagnostics only: draws nothing
    if ((intptr_t)ref == 1) ++g_count_before3d; else ++g_count_2d;
    return 1;
}

int draw_cb(XPLMDrawingPhase, int, void*) {
    int rtype = XPLMGetDatai(dr_render_type);
    ++g_cb_calls;
    ++g_cb_types[(rtype >= 0 && rtype < 8) ? rtype : 7];
    if (!g_cb_first_logged) {
        g_cb_first_logged = true;
        log("spike: first Modern3D callback: world_render_type=%d reverse_z=%d", rtype, XPLMGetDatai(dr_rev_z));
    }
    if (rtype != 0) return 1;  // regular 3-D pass only (no reflections etc.)
    double t0 = now_us();
    if (!g_gl_ready && !g_gl_failed) {
        g_gl_ready = init_gl();
        g_gl_failed = !g_gl_ready;
        if (g_gl_failed) log("spike: failing safe - test drawing turned off");
    }
    if (!g_gl_ready) return 1;

    // Collect last GPU timings that are ready (never stall).
    for (int i = 0; i < 4; ++i)
        if (g_q_pending[i]) {
            GLint avail = 0;
            glGetQueryObjectiv(g_q[i], GL_QUERY_RESULT_AVAILABLE, &avail);
            if (avail) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(g_q[i], GL_QUERY_RESULT, &ns);
                g_last_gpu_ms = ns / 1e6;
                g_q_pending[i] = false;
            }
        }

    size_t have = g_xyz.size() / 3;
    if (have > g_uploaded) {  // incremental upload of newly probed lamps
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(g_uploaded * 12), (GLsizeiptr)((have - g_uploaded) * 12), &g_xyz[g_uploaded * 3]);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        g_uploaded = have;
    }
    if (g_uploaded == 0) { g_cpu_accum_this_frame += now_us() - t0; return 1; }

    Affine a = make_affine(false);
    if (!a.ok) return 1;
    float mvf[16], pf[16];
    int vp[4];
    XPLMGetDatavf(dr_mv, mvf, 0, 16);
    XPLMGetDatavf(dr_proj, pf, 0, 16);
    XPLMGetDatavi(dr_viewport, vp, 0, 4);
    double mv[16], p[16], w[16] = {}, t[16], mvp[16];
    for (int i = 0; i < 16; ++i) { mv[i] = mvf[i]; p[i] = pf[i]; }
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) w[c * 4 + r] = a.M.m[c][r];
    w[12] = a.L0.x; w[13] = a.L0.y; w[14] = a.L0.z; w[15] = 1;
    mul4(mv, w, t);
    mul4(p, t, mvp);
    float mvpf[16];
    for (int i = 0; i < 16; ++i) mvpf[i] = (float)mvp[i];
    Vec3 cam_local{XPLMGetDataf(dr_view_x), XPLMGetDataf(dr_view_y), XPLMGetDataf(dr_view_z)};
    Vec3 cam = a.Minv.apply(cam_local - a.L0);
    double vfov = XPLMGetDataf(dr_fov) * geo::kDeg;
    double px_ang = 2.0 * std::tan(vfov / 2) / std::max(vp[3] - vp[1], 1);  // vp = l,b,r,t
    float vis = std::max(XPLMGetDataf(dr_vis), 100.0f);
    float ext = g_ext_override >= 0 ? g_ext_override : 3.912f / vis;
    bool rev = XPLMGetDatai(dr_rev_z) != 0;

    XPLMSetGraphicsState(0, 0, 0, 0, 1, 1, 0);  // no fog/tex/lighting/alpha-test; blend on; depth test on; no depth write
    glBlendFunc(GL_ONE, GL_ONE);
    glDepthFunc(rev ? GL_GEQUAL : GL_LEQUAL);
    glUseProgram(g_prog);
    glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvpf);
    glUniform3f(u_cam, (float)cam.x, (float)cam.y, (float)cam.z);
    glUniform2f(u_px, 2.0f / std::max(vp[2] - vp[0], 1), 2.0f / std::max(vp[3] - vp[1], 1));
    glUniform1f(u_omega_px, (float)(px_ang * px_ang));
    glUniform1f(u_intensity, g_intensity_cd);
    glUniform1f(u_scale, g_radiance_scale);
    glUniform1f(u_ext, ext);
    glUniform1f(u_min_px, g_min_px);
    glUniform3f(u_color, g_color[0], g_color[1], g_color[2]);
    glBindVertexArray(g_vao);
    int qi = g_q_idx;
    bool timing = !g_q_pending[qi];
    if (timing) glBeginQuery(GL_TIME_ELAPSED, g_q[qi]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)g_uploaded);
    if (timing) { glEndQuery(GL_TIME_ELAPSED); g_q_pending[qi] = true; g_q_idx = (qi + 1) & 3; }
    glBindVertexArray(0);
    glUseProgram(0);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);  // X-Plane's expected default
    glDepthFunc(rev ? GL_GEQUAL : GL_LEQUAL);

    g_cpu_accum_this_frame += now_us() - t0;
    ++g_calls_this_frame;
    g_drawn_this_frame += (int)g_uploaded;
    return 1;
}

// ---------------------------------------------------------------------------------------------
float pct(std::vector<float>& v, double q) {
    if (v.empty()) return 0;
    size_t k = std::min(v.size() - 1, (size_t)(q * (v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

float loop_cb(float, float, int, void*) {
    if (!g_enabled) return 0.25f;
    probe_some(2000.0);  // 2 ms budget, only until all lamps are placed

    // Close this frame's stats sample.
    g_win.push_back({(float)g_cpu_accum_this_frame, (float)g_last_gpu_ms, XPLMGetDataf(dr_frame_period) * 1000.0f, g_drawn_this_frame});
    g_cpu_accum_this_frame = 0;
    g_calls_this_frame = 0;
    g_drawn_this_frame = 0;

    static double last = now_us();
    if (now_us() - last > 5e6 && !g_win.empty()) {
        last = now_us();
        std::vector<float> cpu;
        double gs = 0, fs = 0, cs = 0;
        float cmax = 0;
        for (auto& s : g_win) { cpu.push_back(s.cpu_us); cs += s.cpu_us; gs += s.gpu_ms; fs += s.frame_ms; cmax = std::max(cmax, s.cpu_us); }
        size_t n = g_win.size();
        g_stat_cpu_avg = (float)(cs / n);
        g_stat_cpu_p95 = pct(cpu, 0.95);
        g_stat_cpu_max = cmax;
        g_stat_gpu_avg = (float)(gs / n);
        g_stat_frame_avg = (float)(fs / n);
        if (g_affine_err_m < 0 || XPLMGetDatai(dr_paused) == 0) make_affine(true);
        char row[256];
        std::snprintf(row, sizeof row, "%.1f,%zu,%.1f,%.1f,%.1f,%.3f,%.2f,%.3f,%.0f,%.1f", XPLMGetDataf(dr_zulu), g_uploaded,
                      g_stat_cpu_avg, g_stat_cpu_p95, g_stat_cpu_max, g_stat_gpu_avg, g_stat_frame_avg, g_affine_err_m,
                      XPLMGetDataf(dr_vis), g_probe_ms_total);
        g_csv.push_back(row);
        if (g_log_stats)
            log("spike: callbacks modern3d_after=%d modern3d_before=%d window2d=%d by_type=[%d,%d,%d,%d,%d,%d,%d,%d] placed=%zu gl_ready=%d gl_failed=%d",
                g_cb_calls, g_count_before3d, g_count_2d, g_cb_types[0], g_cb_types[1], g_cb_types[2], g_cb_types[3], g_cb_types[4],
                g_cb_types[5], g_cb_types[6], g_cb_types[7], g_xyz.size() / 3, (int)g_gl_ready, (int)g_gl_failed);
        g_cb_calls = g_count_before3d = g_count_2d = 0;
        std::memset(g_cb_types, 0, sizeof g_cb_types);
        if (g_log_stats)
            log("spike: lamps=%zu/%zu cpu_us avg=%.1f p95=%.1f max=%.1f gpu_ms=%.3f frame_ms=%.2f affine_err_m=%.3f probe_ms_total=%.0f",
                g_uploaded, g_plan.size(), g_stat_cpu_avg, g_stat_cpu_p95, g_stat_cpu_max, g_stat_gpu_avg, g_stat_frame_avg,
                g_affine_err_m, g_probe_ms_total);
        g_win.clear();
    }
    return -1.0f;  // every frame
}

void dump_csv() {
    std::string path = g_dir + "spike_stats.csv";
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) { log("spike: cannot write %s", path.c_str()); return; }
    std::fputs("zulu_s,lamps,cpu_us_avg,cpu_us_p95,cpu_us_max,gpu_ms_avg,frame_ms_avg,affine_err_m,visibility_m,probe_ms_total\n", f);
    for (auto& r : g_csv) { std::fputs(r.c_str(), f); std::fputc('\n', f); }
    std::fclose(f);
    log("spike: wrote %zu rows to %s", g_csv.size(), path.c_str());
}

void set_enabled(int on) {
    on = on ? 1 : 0;
    if (on == g_enabled) return;
    g_enabled = on;
    if (on) {
        if (g_plan.empty()) build_plan();
        int r_after = XPLMRegisterDrawCallback(draw_cb, xplm_Phase_Modern3D, 0, nullptr);
        int r_before = XPLMRegisterDrawCallback(count_cb, xplm_Phase_Modern3D, 1, (void*)1);
        int r_2d = XPLMRegisterDrawCallback(count_cb, xplm_Phase_Window, 0, (void*)2);
        log("spike: test drawing ON (%zu lamps planned). register Modern3D after=%d before=%d, Window(2D control)=%d", g_plan.size(),
            r_after, r_before, r_2d);
    } else {
        XPLMUnregisterDrawCallback(draw_cb, xplm_Phase_Modern3D, 0, nullptr);
        XPLMUnregisterDrawCallback(count_cb, xplm_Phase_Modern3D, 1, (void*)1);
        XPLMUnregisterDrawCallback(count_cb, xplm_Phase_Window, 0, (void*)2);
        log("spike: test drawing OFF");
    }
    if (g_menu) XPLMCheckMenuItem(g_menu, g_mi_draw, on ? xplm_Menu_Checked : xplm_Menu_Unchecked);
}

// Benchmark viewpoints: 15 km west of the grid centre, over the sea, looking east, local night.
void goto_view(double alt_m) {
    XPLMPlaceUserAtLocation(kCenterLat, kCenterLon - 0.16, (float)alt_m, 90.0f, 0.0f);
    XPLMSetDataf(dr_zulu, 6 * 3600.0f);  // 22:00 PST
    log("spike: placed user at %.0f m", alt_m);
}

// ---- datarefs ----
int geti(void* r) { return *(int*)r; }
void seti(void* r, int v) { if (r == &g_enabled) set_enabled(v); else *(int*)r = v; }
float getf(void* r) { return *(float*)r; }
void setf(void* r, float v) { *(float*)r = v; }
float getf_ro(void* r) { return *(float*)r; }
int getvf(void* r, float* out, int off, int max) {
    if (!out) return 3;
    int n = 0;
    for (int i = off; i < 3 && n < max; ++i) out[n++] = ((float*)r)[i];
    return n;
}
void setvf(void* r, float* in, int off, int max) {
    for (int i = 0; i < max && off + i < 3; ++i) ((float*)r)[off + i] = in[i];
}
std::vector<XPLMDataRef> g_own;

void reg_i(const char* n, int* p) { g_own.push_back(XPLMRegisterDataAccessor(n, xplmType_Int, 1, geti, seti, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, p, p)); }
void reg_f(const char* n, float* p, bool rw) {
    g_own.push_back(XPLMRegisterDataAccessor(n, xplmType_Float, rw, nullptr, nullptr, rw ? getf : getf_ro, rw ? setf : nullptr, nullptr, nullptr,
                                             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, p, p));
}

void register_datarefs() {
    reg_i("lumengrid/spike/enabled", &g_enabled);
    reg_i("lumengrid/spike/log_stats", &g_log_stats);
    reg_f("lumengrid/spike/intensity_cd", &g_intensity_cd, true);
    reg_f("lumengrid/spike/radiance_scale", &g_radiance_scale, true);
    reg_f("lumengrid/spike/min_px", &g_min_px, true);
    reg_f("lumengrid/spike/extinction_override", &g_ext_override, true);
    g_own.push_back(XPLMRegisterDataAccessor("lumengrid/spike/color_rgb", xplmType_FloatArray, 1, nullptr, nullptr, nullptr, nullptr,
                                             nullptr, nullptr, nullptr, nullptr, getvf, setvf, nullptr, nullptr, g_color, g_color));
    reg_f("lumengrid/spike/cpu_us_avg", &g_stat_cpu_avg, false);
    reg_f("lumengrid/spike/cpu_us_p95", &g_stat_cpu_p95, false);
    reg_f("lumengrid/spike/cpu_us_max", &g_stat_cpu_max, false);
    reg_f("lumengrid/spike/gpu_ms_avg", &g_stat_gpu_avg, false);
    reg_f("lumengrid/spike/affine_err_m", &g_affine_err_m, false);
}

// ---- menu ----
enum { M_DRAW = 1, M_LOG, M_DUMP, M_G500, M_G2000, M_G5000, M_G11000, M_BRI_UP, M_BRI_DN, M_SIZE, M_HAZE };
void menu_cb(void*, void* item) {
    switch ((intptr_t)item) {
        case M_BRI_UP: g_radiance_scale *= 2.0f; log("spike: radiance_scale=%g", g_radiance_scale); break;
        case M_BRI_DN: g_radiance_scale *= 0.5f; log("spike: radiance_scale=%g", g_radiance_scale); break;
        case M_SIZE:
            g_min_px = g_min_px >= 4.0f ? 1.0f : g_min_px + 1.0f;
            log("spike: min_px=%g", g_min_px);
            break;
        case M_HAZE:
            g_ext_override = g_ext_override < 0 ? 0.0f : -1.0f;
            log("spike: own haze fade %s", g_ext_override < 0 ? "ON (Koschmieder from visibility)" : "OFF");
            break;
        case M_DRAW: set_enabled(!g_enabled); break;
        case M_LOG:
            g_log_stats = !g_log_stats;
            XPLMCheckMenuItem(g_menu, g_mi_log, g_log_stats ? xplm_Menu_Checked : xplm_Menu_Unchecked);
            break;
        case M_DUMP: dump_csv(); break;
        case M_G500: goto_view(500); break;
        case M_G2000: goto_view(2000); break;
        case M_G5000: goto_view(5000); break;
        case M_G11000: goto_view(11000); break;
    }
}

XPLMDataRef find(const char* n) {
    XPLMDataRef r = XPLMFindDataRef(n);
    if (!r) log("spike: dataref missing: %s", n);
    return r;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
PLUGIN_API int XPluginStart(char* name, char* sig, char* desc) {
    std::strcpy(name, "LumenGrid Spike");
    std::strcpy(sig, "claude.lumengrid.spike");
    std::strcpy(desc, "LumenGrid checkpoint-1 test: 100k GPU-drawn lamps. Built and optimized by Claude.");
    XPLMEnableFeature("XPLM_USE_NATIVE_PATHS", 1);
    log_banner("LumenGrid Spike", "0.1.0");

    char path[512];
    XPLMGetPluginInfo(XPLMGetMyID(), nullptr, path, nullptr, nullptr);
    g_dir = path;
    for (int i = 0; i < 2; ++i) g_dir = g_dir.substr(0, g_dir.find_last_of("\\/"));  // ...\LumenGridSpike
    g_dir += "\\";

    dr_mv = find("sim/graphics/view/modelview_matrix");
    dr_proj = find("sim/graphics/view/projection_matrix");
    dr_viewport = find("sim/graphics/view/viewport");
    dr_rev_z = find("sim/graphics/view/is_reverse_float_z");
    dr_render_type = find("sim/graphics/view/world_render_type");
    dr_view_x = find("sim/graphics/view/view_x");
    dr_view_y = find("sim/graphics/view/view_y");
    dr_view_z = find("sim/graphics/view/view_z");
    dr_vis = find("sim/graphics/view/visibility_effective_m");
    dr_fov = find("sim/graphics/view/vertical_field_of_view_deg");
    dr_hdr = find("sim/graphics/settings/HDR_on");
    dr_frame_period = find("sim/operation/misc/frame_rate_period");
    dr_zulu = find("sim/time/zulu_time_sec");
    dr_paused = find("sim/time/paused");
    for (XPLMDataRef r : {dr_mv, dr_proj, dr_viewport, dr_rev_z, dr_render_type, dr_view_x, dr_view_y, dr_view_z, dr_vis, dr_fov, dr_hdr,
                          dr_frame_period, dr_zulu, dr_paused})
        if (!r) { log("spike: required dataref missing, not starting"); return 0; }

    g_probe = XPLMCreateProbe(xplm_ProbeY);
    register_datarefs();

    int top = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "LumenGrid Spike", nullptr, 0);
    g_menu = XPLMCreateMenu("LumenGrid Spike", XPLMFindPluginsMenu(), top, menu_cb, nullptr);
    g_mi_draw = XPLMAppendMenuItem(g_menu, "Draw 100k test lamps (LA)", (void*)M_DRAW, 0);
    g_mi_log = XPLMAppendMenuItem(g_menu, "Log stats every 5 s", (void*)M_LOG, 0);
    XPLMCheckMenuItem(g_menu, g_mi_log, xplm_Menu_Checked);
    XPLMAppendMenuItem(g_menu, "Write spike_stats.csv", (void*)M_DUMP, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Go to view: 500 m, night", (void*)M_G500, 0);
    XPLMAppendMenuItem(g_menu, "Go to view: 2,000 m, night", (void*)M_G2000, 0);
    XPLMAppendMenuItem(g_menu, "Go to view: 5,000 m, night", (void*)M_G5000, 0);
    XPLMAppendMenuItem(g_menu, "Go to view: 11,000 m, night", (void*)M_G11000, 0);
    XPLMAppendMenuSeparator(g_menu);
    XPLMAppendMenuItem(g_menu, "Brightness x2", (void*)M_BRI_UP, 0);
    XPLMAppendMenuItem(g_menu, "Brightness /2", (void*)M_BRI_DN, 0);
    XPLMAppendMenuItem(g_menu, "Dot size: next (1-4 px)", (void*)M_SIZE, 0);
    XPLMAppendMenuItem(g_menu, "Own haze fade on/off", (void*)M_HAZE, 0);

    XPLMCreateFlightLoop_t fl{sizeof(XPLMCreateFlightLoop_t), xplm_FlightLoop_Phase_AfterFlightModel, loop_cb, nullptr};
    g_loop = XPLMCreateFlightLoop(&fl);
    XPLMScheduleFlightLoop(g_loop, 0.25f, 1);
    return 1;
}

PLUGIN_API void XPluginStop() {
    set_enabled(0);
    if (!g_csv.empty()) dump_csv();
    if (g_loop) XPLMDestroyFlightLoop(g_loop);
    for (auto r : g_own) XPLMUnregisterDataAccessor(r);
    if (g_probe) XPLMDestroyProbe(g_probe);
    if (g_menu) XPLMDestroyMenu(g_menu);
}

PLUGIN_API int XPluginEnable() { return 1; }
PLUGIN_API void XPluginDisable() {
    set_enabled(0);
    // No GL context is guaranteed here (Vulkan interop), so GL objects are not deleted outside a
    // draw callback. The spike accepts this small leak across disable/enable; the real plugin
    // frees them from its last draw callback before unregistering.
    g_gl_ready = false;
    g_gl_failed = false;
    (void)&free_gl;
}
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int, void*) {}
