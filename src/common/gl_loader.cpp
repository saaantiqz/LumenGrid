// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#include "common/gl_loader.h"

namespace lg::gl {
#define LG_GL_DEF(ret, name, args) PFN_##name name = nullptr;
LG_GL_FUNCS(LG_GL_DEF)
#undef LG_GL_DEF

static void* proc(const char* n) {
    void* p = (void*)wglGetProcAddress(n);
    // wglGetProcAddress may return small sentinel values instead of null on failure.
    if (p == nullptr || p == (void*)1 || p == (void*)2 || p == (void*)3 || p == (void*)-1) {
        static HMODULE gl32 = GetModuleHandleA("opengl32.dll");
        p = gl32 ? (void*)GetProcAddress(gl32, n) : nullptr;
    }
    return p;
}

bool load(const char** missing) {
#define LG_GL_LOAD(ret, name, args)                         \
    name = reinterpret_cast<PFN_##name>(proc(#name));       \
    if (!name) { if (missing) *missing = #name; return false; }
    LG_GL_FUNCS(LG_GL_LOAD)
#undef LG_GL_LOAD
    return true;
}
}  // namespace lg::gl
