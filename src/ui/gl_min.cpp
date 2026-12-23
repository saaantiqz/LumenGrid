// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "ui/gl_min.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ui::gl {
#define LG_GL_DEF(R, N, A) R(LG_GL* N) A = nullptr;
LG_GL_CORE(LG_GL_DEF)
LG_GL_EXT(LG_GL_DEF)
#undef LG_GL_DEF

namespace {
void* find(const char* name) {
#if defined(_WIN32)
    HMODULE m = GetModuleHandleA("opengl32.dll");
    if (!m) return nullptr;
    if (void* p = (void*)GetProcAddress(m, name)) return p;
    using Wgl = PROC(WINAPI*)(LPCSTR);
    const Wgl wgl = (Wgl)(void*)GetProcAddress(m, "wglGetProcAddress");
    void* p = wgl ? (void*)wgl(name) : nullptr;
    return (intptr_t)p > 3 || (intptr_t)p < -1 ? p : nullptr;  // some drivers return 1, 2, 3 or -1 for "no"
#else
    if (void* p = dlsym(RTLD_DEFAULT, name)) return p;
#if defined(__APPLE__)
    static void* lib = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY | RTLD_LOCAL);
#else
    static void* lib = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
#endif
    return lib ? dlsym(lib, name) : nullptr;
#endif
}
}  // namespace

bool load() {
    static int state = 0;  // 0 not tried, 1 fine, 2 missing
    if (!state) {
        bool ok = true;
#define LG_GL_GET(R, N, A) N = (decltype(N))find("gl" #N);
#define LG_GL_NEED(R, N, A) ok = ok && N;
        LG_GL_CORE(LG_GL_GET)
        LG_GL_EXT(LG_GL_GET)
        LG_GL_CORE(LG_GL_NEED)  // the others are only used when they exist
#undef LG_GL_GET
#undef LG_GL_NEED
        state = ok ? 1 : 2;
    }
    return state == 1;
}
}  // namespace ui::gl
