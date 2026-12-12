// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Minimal OpenGL function loader (no third-party code). Only what LumenGrid uses.
#include <windows.h>
#include <GL/gl.h>

#include <cstddef>
#include <cstdint>

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;
typedef uint64_t GLuint64;

#define GL_ARRAY_BUFFER 0x8892
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_TIME_ELAPSED 0x88BF
#define GL_QUERY_RESULT 0x8866
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_GEQUAL 0x0206
#define GL_LEQUAL 0x0203
#define GL_FUNC_ADD 0x8006

// X-macro: return type, name, parameters
#define LG_GL_FUNCS(X)                                                                     \
    X(GLuint, glCreateShader, (GLenum))                                                    \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))         \
    X(void, glCompileShader, (GLuint))                                                     \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint*))                                       \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                      \
    X(void, glDeleteShader, (GLuint))                                                      \
    X(GLuint, glCreateProgram, (void))                                                     \
    X(void, glAttachShader, (GLuint, GLuint))                                              \
    X(void, glLinkProgram, (GLuint))                                                       \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint*))                                      \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                     \
    X(void, glDeleteProgram, (GLuint))                                                     \
    X(void, glUseProgram, (GLuint))                                                        \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar*))                                \
    X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*))               \
    X(void, glUniform1f, (GLint, GLfloat))                                                 \
    X(void, glUniform2f, (GLint, GLfloat, GLfloat))                                        \
    X(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat))                               \
    X(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                      \
    X(void, glGenBuffers, (GLsizei, GLuint*))                                              \
    X(void, glDeleteBuffers, (GLsizei, const GLuint*))                                     \
    X(void, glBindBuffer, (GLenum, GLuint))                                                \
    X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum))                       \
    X(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void*))                  \
    X(void, glGenVertexArrays, (GLsizei, GLuint*))                                         \
    X(void, glDeleteVertexArrays, (GLsizei, const GLuint*))                                \
    X(void, glBindVertexArray, (GLuint))                                                   \
    X(void, glEnableVertexAttribArray, (GLuint))                                           \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
    X(void, glVertexAttribDivisor, (GLuint, GLuint))                                       \
    X(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei))                      \
    X(void, glBlendEquation, (GLenum))                                                     \
    X(void, glGenQueries, (GLsizei, GLuint*))                                              \
    X(void, glDeleteQueries, (GLsizei, const GLuint*))                                     \
    X(void, glBeginQuery, (GLenum, GLuint))                                                \
    X(void, glEndQuery, (GLenum))                                                          \
    X(void, glGetQueryObjectiv, (GLuint, GLenum, GLint*))                                  \
    X(void, glGetQueryObjectui64v, (GLuint, GLenum, GLuint64*))

namespace lg::gl {
#define LG_GL_DECL(ret, name, args) using PFN_##name = ret(APIENTRY*) args; extern PFN_##name name;
LG_GL_FUNCS(LG_GL_DECL)
#undef LG_GL_DECL

// Must be called with X-Plane's GL context current (inside a draw callback). Returns false and
// names the first missing function if any entry point is unavailable.
bool load(const char** missing);
}  // namespace lg::gl
