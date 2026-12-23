// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// The few old-style OpenGL calls the fallback drawing needs, looked up at run time in the OpenGL X-Plane has loaded: no
// OpenGL headers and nothing extra to link on any platform.
namespace ui::gl {
#if defined(_WIN32)
#define LG_GL __stdcall
#else
#define LG_GL
#endif
enum : unsigned {
    TRIANGLES = 4, TRIANGLE_FAN = 6, FRONT_FACE = 0x0B46, CULL_FACE = 0x0B44, CULL_FACE_MODE = 0x0B45, DEPTH_TEST = 0x0B71, STENCIL_TEST = 0x0B90,
    BLEND = 0x0BE2, SCISSOR_TEST = 0x0C11, TEXTURE_2D = 0x0DE1, UBYTE = 0x1401, USHORT = 0x1403, FLOAT_T = 0x1406, MODELVIEW = 0x1700, RGBA = 0x1908,
    TEXTURE_ENV = 0x2300, TEXTURE_ENV_MODE = 0x2200, MODULATE = 0x2100, LINEAR = 0x2601, MAG_FILTER = 0x2800, MIN_FILTER = 0x2801, WRAP_S = 0x2802,
    WRAP_T = 0x2803, CLAMP_TO_EDGE = 0x812F, VERTEX_ARRAY = 0x8074, COLOR_ARRAY = 0x8076, TEXCOORD_ARRAY = 0x8078, ARRAY_BUFFER = 0x8892,
    ELEMENT_ARRAY_BUFFER = 0x8893, CURRENT_PROGRAM = 0x8B8D, FRAMEBUFFER_BINDING = 0x8CA6, VIEWPORT = 0x0BA2, SRC_ALPHA = 0x0302, ONE_MINUS_SRC_ALPHA = 0x0303,
    ONE = 1, VERSION = 0x1F02, RENDERER = 0x1F01, UNPACK_ROW_LENGTH = 0x0CF2, UNPACK_ALIGNMENT = 0x0CF5,
    ENABLE_BIT = 0x2000, COLOR_BUFFER_BIT = 0x4000, TRANSFORM_BIT = 0x1000, SCISSOR_BIT = 0x80000, TEXTURE_BIT = 0x40000, CLIENT_ALL = 0xFFFFFFFF
};
#define LG_GL_CORE(X)                                                                                                                 \
    X(void, PushAttrib, (unsigned)) X(void, PopAttrib, ()) X(void, PushClientAttrib, (unsigned)) X(void, PopClientAttrib, ())          \
    X(void, Enable, (unsigned)) X(void, Disable, (unsigned)) X(void, EnableClientState, (unsigned)) X(void, MatrixMode, (unsigned))    \
    X(void, PushMatrix, ()) X(void, PopMatrix, ()) X(void, Translatef, (float, float, float)) X(void, Scalef, (float, float, float))   \
    X(void, VertexPointer, (int, unsigned, int, const void*)) X(void, TexCoordPointer, (int, unsigned, int, const void*))              \
    X(void, ColorPointer, (int, unsigned, int, const void*)) X(void, DrawElements, (unsigned, int, unsigned, const void*))             \
    X(void, Scissor, (int, int, int, int)) X(void, TexEnvi, (unsigned, unsigned, int)) X(void, TexParameteri, (unsigned, unsigned, int)) \
    X(void, TexImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void*)) X(void, PixelStorei, (unsigned, int))    \
    X(void, DeleteTextures, (int, const unsigned*)) X(void, GetIntegerv, (unsigned, int*)) X(unsigned char, IsEnabled, (unsigned))     \
    X(const unsigned char*, GetString, (unsigned)) X(unsigned, GetError, ()) X(void, Begin, (unsigned)) X(void, End, ())               \
    X(void, Vertex2f, (float, float)) X(void, Color4f, (float, float, float, float))
#define LG_GL_EXT(X)                                                                                                                  \
    X(void, UseProgram, (unsigned)) X(void, BindBuffer, (unsigned, unsigned)) X(void, BlendFuncSeparate, (unsigned, unsigned, unsigned, unsigned))
#define LG_GL_DECL(R, N, A) extern R(LG_GL* N) A;
LG_GL_CORE(LG_GL_DECL)
LG_GL_EXT(LG_GL_DECL)
#undef LG_GL_DECL
// Fills the pointers; call it from a drawing callback. False if a needed call is missing.
bool load();
}  // namespace ui::gl
