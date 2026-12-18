// The OpenGL calls the renderer uses: the OpenGL ES 2.0 subset that vitaGL
// provides on the Vita, and that desktop OpenGL 2.1 also has. Functions
// newer than OpenGL 1.1 go through this table, because Windows only exports
// 1.1; on the Vita the table points straight at vitaGL.
#pragma once

#if defined(__vita__)
#include <vitaGL.h>
#elif defined(__WIIU__)
#include "gfx/gx2gl.h"   // the subset on the Wii U's GX2
#else
#include <SDL_opengl.h>
#endif

namespace ts::gl {

#define TS_GL_FUNCTIONS(X)                                                                                             \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture, glActiveTexture)                                                         \
    X(PFNGLCREATESHADERPROC, CreateShader, glCreateShader)                                                            \
    X(PFNGLSHADERSOURCEPROC, ShaderSource, glShaderSource)                                                            \
    X(PFNGLCOMPILESHADERPROC, CompileShader, glCompileShader)                                                         \
    X(PFNGLGETSHADERIVPROC, GetShaderiv, glGetShaderiv)                                                               \
    X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog, glGetShaderInfoLog)                                                \
    X(PFNGLDELETESHADERPROC, DeleteShader, glDeleteShader)                                                            \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram, glCreateProgram)                                                         \
    X(PFNGLATTACHSHADERPROC, AttachShader, glAttachShader)                                                            \
    X(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation, glBindAttribLocation)                                          \
    X(PFNGLLINKPROGRAMPROC, LinkProgram, glLinkProgram)                                                               \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv, glGetProgramiv)                                                            \
    X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog, glGetProgramInfoLog)                                             \
    X(PFNGLDELETEPROGRAMPROC, DeleteProgram, glDeleteProgram)                                                         \
    X(PFNGLUSEPROGRAMPROC, UseProgram, glUseProgram)                                                                  \
    X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation, glGetUniformLocation)                                          \
    X(PFNGLUNIFORM1IPROC, Uniform1i, glUniform1i)                                                                     \
    X(PFNGLUNIFORM4FPROC, Uniform4f, glUniform4f)                                                                     \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray, glEnableVertexAttribArray)                           \
    X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer, glVertexAttribPointer)                                       \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers, glGenFramebuffers)                                                   \
    X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers, glDeleteFramebuffers)                                          \
    X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer, glBindFramebuffer)                                                   \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D, glFramebufferTexture2D)                                    \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus, glCheckFramebufferStatus)                              \
    X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers, glGenRenderbuffers)                                                \
    X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer, glBindRenderbuffer)                                                \
    X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage, glRenderbufferStorage)                                       \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer, glFramebufferRenderbuffer)                           \
    X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers, glDeleteRenderbuffers)                                      \
    X(PFNGLGENBUFFERSPROC, GenBuffers, glGenBuffers)                                                                  \
    X(PFNGLDELETEBUFFERSPROC, DeleteBuffers, glDeleteBuffers)                                                         \
    X(PFNGLBINDBUFFERPROC, BindBuffer, glBindBuffer)                                                                  \
    X(PFNGLBUFFERDATAPROC, BufferData, glBufferData)

// On the Vita, vitaGL declares the functions themselves but not the PFN
// typedefs, so the table takes each function's own type.
#if defined(__vita__) || defined(__WIIU__)
#define TS_GL_TYPE(type, real) decltype(&::real)
#else
#define TS_GL_TYPE(type, real) type
#endif

#define TS_GL_DECLARE(type, name, real) extern TS_GL_TYPE(type, real) name;
TS_GL_FUNCTIONS(TS_GL_DECLARE)
#undef TS_GL_DECLARE

// Fills the table; `get` looks a function up by name (SDL_GL_GetProcAddress
// on PC). Returns the name of the first one missing, or null.
const char *load(void *(*get)(const char *name));

} // namespace ts::gl
