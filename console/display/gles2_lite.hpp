// gles2_lite: the OpenGL ES 2.0 entry points the display pipeline (display_gl.*) needs, behind a table of function pointers.
// No GL, SDL or EGL header is included anywhere in console/display: the frontend fills the table (SDL_GL_GetProcAddress,
// eglGetProcAddress, a recording stub in tests) and DisplayGl only ever calls through it. Types and enums are this header's own
// (namespaced), so nothing here can collide with a system GL header or with GLEW/glad.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#if defined(_WIN32) && !defined(_WIN64)
#define EMBER_GLAPI __stdcall
#else
#define EMBER_GLAPI
#endif

namespace ember::display::gl {

typedef uint32_t GLenum;
typedef uint32_t GLbitfield;
typedef uint32_t GLuint;
typedef int32_t GLint;
typedef int32_t GLsizei;
typedef float GLfloat;
typedef uint8_t GLboolean;
typedef uint8_t GLubyte;
typedef char GLchar;
typedef std::ptrdiff_t GLsizeiptr;
typedef void* GLsync;
typedef uint64_t GLuint64;

enum : GLenum {
  NO_ERROR_ = 0,
  FALSE_ = 0,
  TRIANGLES = 0x0004,
  TRIANGLE_STRIP = 0x0005,
  TEXTURE_2D = 0x0DE1,
  TEXTURE_MAG_FILTER = 0x2800,
  TEXTURE_MIN_FILTER = 0x2801,
  TEXTURE_WRAP_S = 0x2802,
  TEXTURE_WRAP_T = 0x2803,
  NEAREST = 0x2600,
  LINEAR = 0x2601,
  CLAMP_TO_EDGE = 0x812F,
  UNSIGNED_BYTE = 0x1401,
  FLOAT = 0x1406,
  LUMINANCE = 0x1909,
  RGBA = 0x1908,
  UNPACK_ALIGNMENT = 0x0CF5,
  UNPACK_ROW_LENGTH = 0x0CF2,
  PACK_ALIGNMENT = 0x0D05,
  FRAMEBUFFER = 0x8D40,
  COLOR_ATTACHMENT0 = 0x8CE0,
  FRAMEBUFFER_COMPLETE = 0x8CD5,
  VERTEX_SHADER = 0x8B31,
  FRAGMENT_SHADER = 0x8B30,
  COMPILE_STATUS = 0x8B81,
  LINK_STATUS = 0x8B82,
  INFO_LOG_LENGTH = 0x8B84,
  ARRAY_BUFFER = 0x8892,
  STATIC_DRAW = 0x88E4,
  TEXTURE0 = 0x84C0,
  COLOR_BUFFER_BIT = 0x00004000,
  RENDERER = 0x1F01,
  VERSION = 0x1F02,
  SHADING_LANGUAGE_VERSION = 0x8B8C,
  HIGH_FLOAT = 0x8DF2,
  DITHER = 0x0BD0,
  BLEND = 0x0BE2,
  DEPTH_TEST = 0x0B71,
  SCISSOR_TEST = 0x0C11,
  CULL_FACE = 0x0B44,
  MAX_TEXTURE_SIZE = 0x0D33,
  PROGRAM_BINARY_RETRIEVABLE_HINT = 0x8257,
  PROGRAM_BINARY_LENGTH = 0x8741,
  NUM_PROGRAM_BINARY_FORMATS = 0x87FE,
  PROGRAM_BINARY_FORMATS = 0x87FF,
  VENDOR = 0x1F00,
  SYNC_GPU_COMMANDS_COMPLETE = 0x9117,
  ALREADY_SIGNALED = 0x911A,
  CONDITION_SATISFIED = 0x911C,
  SYNC_FLUSH_COMMANDS_BIT = 0x00000001,
  COMPUTE_SHADER = 0x91B9,
  SHADER_STORAGE_BUFFER = 0x90D2,
  DYNAMIC_COPY = 0x88EA,
  TEXTURE_FETCH_BARRIER_BIT = 0x00000008,
  WRITE_ONLY = 0x88B9,
  RGBA8 = 0x8058,
  RGBA32UI = 0x8D70,
  RGBA_INTEGER = 0x8D99,
  UNSIGNED_INT = 0x1405,
  MAX_COMPUTE_WORK_GROUP_INVOCATIONS = 0x90EB,
};

// Every entry point is listed once, here: the struct members, load() and Gles2::complete() are all generated from this list.
#define EMBER_GLES2_FUNCS(X)                                                                                                    \
  X(ActiveTexture, void, (GLenum))                                                                                              \
  X(AttachShader, void, (GLuint, GLuint))                                                                                       \
  X(BindAttribLocation, void, (GLuint, GLuint, const GLchar*))                                                                  \
  X(BindBuffer, void, (GLenum, GLuint))                                                                                         \
  X(BindFramebuffer, void, (GLenum, GLuint))                                                                                    \
  X(BindTexture, void, (GLenum, GLuint))                                                                                        \
  X(BufferData, void, (GLenum, GLsizeiptr, const void*, GLenum))                                                                \
  X(CheckFramebufferStatus, GLenum, (GLenum))                                                                                   \
  X(Clear, void, (GLbitfield))                                                                                                  \
  X(ClearColor, void, (GLfloat, GLfloat, GLfloat, GLfloat))                                                                     \
  X(CompileShader, void, (GLuint))                                                                                              \
  X(CreateProgram, GLuint, (void))                                                                                              \
  X(CreateShader, GLuint, (GLenum))                                                                                             \
  X(DeleteBuffers, void, (GLsizei, const GLuint*))                                                                              \
  X(DeleteFramebuffers, void, (GLsizei, const GLuint*))                                                                         \
  X(DeleteProgram, void, (GLuint))                                                                                              \
  X(DeleteShader, void, (GLuint))                                                                                               \
  X(DeleteTextures, void, (GLsizei, const GLuint*))                                                                             \
  X(Disable, void, (GLenum))                                                                                                    \
  X(DrawArrays, void, (GLenum, GLint, GLsizei))                                                                                 \
  X(EnableVertexAttribArray, void, (GLuint))                                                                                    \
  X(FramebufferTexture2D, void, (GLenum, GLenum, GLenum, GLuint, GLint))                                                        \
  X(GenBuffers, void, (GLsizei, GLuint*))                                                                                       \
  X(GenFramebuffers, void, (GLsizei, GLuint*))                                                                                  \
  X(GenTextures, void, (GLsizei, GLuint*))                                                                                      \
  X(GetError, GLenum, (void))                                                                                                   \
  X(GetIntegerv, void, (GLenum, GLint*))                                                                                        \
  X(GetProgramiv, void, (GLuint, GLenum, GLint*))                                                                               \
  X(GetProgramInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                                                              \
  X(GetShaderiv, void, (GLuint, GLenum, GLint*))                                                                                \
  X(GetShaderInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                                                               \
  X(GetShaderPrecisionFormat, void, (GLenum, GLenum, GLint*, GLint*))                                                           \
  X(GetString, const GLubyte*, (GLenum))                                                                                        \
  X(GetUniformLocation, GLint, (GLuint, const GLchar*))                                                                         \
  X(LinkProgram, void, (GLuint))                                                                                                \
  X(PixelStorei, void, (GLenum, GLint))                                                                                         \
  X(ReadPixels, void, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                                                  \
  X(ShaderSource, void, (GLuint, GLsizei, const GLchar* const*, const GLint*))                                                  \
  X(TexImage2D, void, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))                             \
  X(TexParameteri, void, (GLenum, GLenum, GLint))                                                                               \
  X(TexSubImage2D, void, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))                          \
  X(Uniform1f, void, (GLint, GLfloat))                                                                                          \
  X(Uniform1i, void, (GLint, GLint))                                                                                            \
  X(Uniform2f, void, (GLint, GLfloat, GLfloat))                                                                                 \
  X(Uniform4f, void, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                                                               \
  X(UseProgram, void, (GLuint))                                                                                                 \
  X(VertexAttribPointer, void, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                                        \
  X(Viewport, void, (GLint, GLint, GLsizei, GLsizei))

// Entry points that are good to have but not needed (ES 3.0 has them, a table made by hand may not): a missing one is not an error.
#define EMBER_GLES2_OPT_FUNCS(X)                                                                                                \
  X(GetProgramBinary, void, (GLuint, GLsizei, GLsizei*, GLenum*, void*))                                                        \
  X(ProgramBinary, void, (GLuint, GLenum, const void*, GLsizei))                                                                \
  X(ProgramParameteri, void, (GLuint, GLenum, GLint))                                                                           \
  X(FenceSync, GLsync, (GLenum, GLbitfield))                                                                                    \
  X(ClientWaitSync, GLenum, (GLsync, GLbitfield, GLuint64))                                                                     \
  X(DeleteSync, void, (GLsync))                                                                                                 \
  X(ClearBufferuiv, void, (GLenum, GLint, const GLuint*))                                                                       \
  X(Uniform1fv, void, (GLint, GLsizei, const GLfloat*))                                                                         \
  X(Uniform1iv, void, (GLint, GLsizei, const GLint*))                                                                          \
  X(Uniform4iv, void, (GLint, GLsizei, const GLint*))

// The compute entry points of ES 3.1 (the halo in one dispatch, display_gl.cpp). Optional as well; the C names stand apart because one of the short names is a macro on Windows.
#define EMBER_GLES31_FUNCS(X)                                                                                                   \
  X(Dispatch, "glDispatchCompute", void, (GLuint, GLuint, GLuint))                                                              \
  X(MemBarrier, "glMemoryBarrier", void, (GLbitfield))                                                                          \
  X(BindImage, "glBindImageTexture", void, (GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum))                           \
  X(TexStorage, "glTexStorage2D", void, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))                                            \
  X(BindBase, "glBindBufferBase", void, (GLenum, GLuint, GLuint))

// What a picture costs, counted at the four calls that decide it (a plain struct of integers: reading it costs nothing in a release run).
// draws: glDrawArrays and the compute dispatches; switches: glBindFramebuffer to a target other than the one bound; uploads, bytes: pixels sent with glTexImage2D / glTexSubImage2D.
struct GlCounts {
  long long draws = 0, switches = 0, uploads = 0, bytes = 0;
};

// One set for the process (there is one context): ShaderGl and DisplayGl hold copies of the table, and the framebuffer bound last is theirs together.
inline GlCounts g_counts;
inline GLuint g_bound_fbo = 0;

struct Gles2 {
#define EMBER_GLES2_MEMBER(name, ret, args) ret(EMBER_GLAPI* name) args = nullptr;
  EMBER_GLES2_FUNCS(EMBER_GLES2_MEMBER)
#undef EMBER_GLES2_MEMBER
#define EMBER_GLES2_OPT_MEMBER(name, ret, args) ret(EMBER_GLAPI* name) args = nullptr;
  EMBER_GLES2_OPT_FUNCS(EMBER_GLES2_OPT_MEMBER)
#undef EMBER_GLES2_OPT_MEMBER
#define EMBER_GLES31_MEMBER(name, cname, ret, args) ret(EMBER_GLAPI* name) args = nullptr;
  EMBER_GLES31_FUNCS(EMBER_GLES31_MEMBER)
#undef EMBER_GLES31_MEMBER
  // the counted twins of the four calls (the code under display/ uses these)
  void draw(GLenum mode, GLint first, GLsizei n) const { ++g_counts.draws; DrawArrays(mode, first, n); }
  void bind_fbo(GLenum target, GLuint fbo) const { if (fbo != g_bound_fbo) { ++g_counts.switches; g_bound_fbo = fbo; } BindFramebuffer(target, fbo); }
  static int pixel_bytes(GLenum fmt, GLenum type) {
    int ch = 4;
    switch (fmt) { case 0x1909: case 0x1903: case 0x8D94: ch = 1; break; case 0x190A: case 0x8228: ch = 2; break; case 0x1907: ch = 3; break; default: break; }
    return ch * (type == 0x1401 ? 1 : 4);
  }
  void tex_sub(GLenum t, GLint lv, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void* d) const {
    ++g_counts.uploads; g_counts.bytes += (long long)w * h * pixel_bytes(fmt, type);
    TexSubImage2D(t, lv, x, y, w, h, fmt, type, d);
  }
  void tex_image(GLenum t, GLint lv, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum type, const void* d) const {
    if (d) { ++g_counts.uploads; g_counts.bytes += (long long)w * h * pixel_bytes(fmt, type); }
    TexImage2D(t, lv, ifmt, w, h, b, fmt, type, d);
  }
  void dispatch(GLuint x, GLuint y, GLuint z) const { ++g_counts.draws; Dispatch(x, y, z); }
  bool can_compute() const { return Dispatch && MemBarrier && BindImage && TexStorage && BindBase; }   // (the entry points; whether the context has compute shaders its version says)
  bool can_clear_uint() const { return ClearBufferuiv != nullptr; }
  bool can_fence() const { return FenceSync && ClientWaitSync && DeleteSync; }
  bool can_save_programs() const { return GetProgramBinary && ProgramBinary && ProgramParameteri; }

  // get(name, user) resolves a C symbol ("glDrawArrays"); load() fills the table and returns true when every entry resolved.
  // `missing` receives the names that did not (space separated). The caller owns the context: GL 2.0 core entry points of an
  // ES 2.0 context resolve through SDL_GL_GetProcAddress / eglGetProcAddress on every platform this targets.
  bool load(void* (*get)(const char*, void*), void* user, std::string& missing) {
    missing.clear();
#define EMBER_GLES2_LOAD(name, ret, args)                                                                                       \
  {                                                                                                                             \
    void* p = get("gl" #name, user);                                                                                            \
    name = reinterpret_cast<ret(EMBER_GLAPI*) args>(p);                                                                         \
    if (!p) missing += (missing.empty() ? "gl" #name : " gl" #name);                                                            \
  }
    EMBER_GLES2_FUNCS(EMBER_GLES2_LOAD)
#undef EMBER_GLES2_LOAD
#define EMBER_GLES2_OPT_LOAD(name, ret, args) name = reinterpret_cast<ret(EMBER_GLAPI*) args>(get("gl" #name, user));
    EMBER_GLES2_OPT_FUNCS(EMBER_GLES2_OPT_LOAD)
#undef EMBER_GLES2_OPT_LOAD
#define EMBER_GLES31_LOAD(name, cname, ret, args) name = reinterpret_cast<ret(EMBER_GLAPI*) args>(get(cname, user));
    EMBER_GLES31_FUNCS(EMBER_GLES31_LOAD)
#undef EMBER_GLES31_LOAD
    return missing.empty();
  }

  bool complete() const {
    bool ok = true;
#define EMBER_GLES2_CHECK(name, ret, args) ok = ok && name != nullptr;
    EMBER_GLES2_FUNCS(EMBER_GLES2_CHECK)
#undef EMBER_GLES2_CHECK
    return ok;
  }
};

}  // namespace ember::display::gl
