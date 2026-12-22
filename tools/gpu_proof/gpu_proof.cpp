// gpu_proof - the proof for docs/planning/plan_GPU_SHADERS.md: the block spike's voxel world as one hand-written fragment shader
// (GLSL ES 3.00), timed. It uses SDL for the context and the console's own DisplayGl for the screen look; nothing in the product uses it.
//
//   gpu_proof [--window] [--ref DIR] [--write-ref DIR] [--ppm DIR] [--frames N] [--only a,b,...] [--size WxH] [--budget SECONDS] [--dump-data DIR] [--round2]
//
// Sections (all by default): compile, voxel, probe, pipe, update, bands, pictures, screen (screen needs --window), and round 2:
// lights (sun, shadows, lamps, water and sky in the voxel shader, each switched on alone), copies (changing a grid that is kept in three
// copies) and looks (the soft look made three ways).
// Every "finish" time is one frame drawn alone and waited for with glFinish; "flow" is many frames in a row, waited for at the end.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

// The proof swaps the two picture textures inside DisplayGl for its own (the product will get a proper call for that).
#define private public
#include "display_gl.hpp"
#undef private
#include "world.hpp"

using namespace ember::display;
typedef ember::display::gl::GLuint GLuint;
typedef ember::display::gl::GLint GLint;
typedef ember::display::gl::GLsizei GLsizei;
typedef ember::display::gl::GLenum GLenum;

#include "other_frags.inc"
static const char kVoxel[] =
#include "voxel_frag.inc"
    ;

static const char kLight[] =
#include "light_frag.inc"
    ;

// ------------------------------------------------------------------ the OpenGL ES 3.0 entry points
struct Gl3 {
#define GL3_FUNCS(X)                                                                                                             \
  X(TexImage3D, void, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))                     \
  X(TexSubImage3D, void, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void*))           \
  X(FramebufferTextureLayer, void, (GLenum, GLenum, GLuint, GLint, GLint))                                                       \
  X(DrawBuffers, void, (GLsizei, const GLenum*))                                                                                 \
  X(ClearBufferuiv, void, (GLenum, GLint, const GLuint*))                                                                        \
  X(Uniform3i, void, (GLint, GLint, GLint, GLint))                                                                               \
  X(Uniform4i, void, (GLint, GLint, GLint, GLint, GLint))                                                                        \
  X(Uniform3f, void, (GLint, float, float, float))                                                                               \
  X(FenceSync, void*, (GLenum, GLuint))                                                                                          \
  X(ClientWaitSync, GLenum, (void*, GLuint, uint64_t))                                                                           \
  X(DeleteSync, void, (void*))                                                                                                   \
  X(GetStringi, const uint8_t*, (GLenum, GLuint))                                                                                \
  X(GetProgramBinary, void, (GLuint, GLsizei, GLsizei*, GLenum*, void*))                                                         \
  X(ProgramBinary, void, (GLuint, GLenum, const void*, GLsizei))                                                                 \
  X(ProgramParameteri, void, (GLuint, GLenum, GLint))                                                                            \
  X(Finish, void, (void))                                                                                                        \
  X(Flush, void, (void))                                                                                                         \
  X(Enable, void, (GLenum))                                                                                                      \
  X(Scissor, void, (GLint, GLint, GLsizei, GLsizei))                                                                             \
  X(BlitFramebuffer, void, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLuint, GLenum))
#define M(name, ret, args) ret(EMBER_GLAPI* name) args = nullptr;
  GL3_FUNCS(M)
#undef M
};
static ember::display::gl::Gles2 g;
static Gl3 g3;
enum : GLenum { T3D = 0x806F, R8UI = 0x8232, RED_INTEGER = 0x8D94, RG8 = 0x822B, RG = 0x8227, R8 = 0x8229, RED = 0x1903, SCISSOR = 0x0C11, COLOR = 0x1800,
                T2D = 0x0DE1, FB = 0x8D40, CA0 = 0x8CE0, UBYTE = 0x1401, SYNC_DONE = 0x9117, NPROGBIN = 0x87FE, PROGBIN_LEN = 0x8741, PROGBIN_HINT = 0x8257 };

static double now_ms() {
  static const double f = 1000.0 / (double)SDL_GetPerformanceFrequency();
  return (double)SDL_GetPerformanceCounter() * f;
}
static std::string read_line(const char* path) {
  FILE* f = std::fopen(path, "rb");
  if (!f) return "";
  char b[256] = {};
  const size_t n = std::fread(b, 1, sizeof b - 1, f);
  std::fclose(f);
  std::string s(b, n);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}
static std::string g_devfreq;                    // the GPU's clock folder, if there is one
static std::string mhz() {
  if (g_devfreq.empty()) return "";
  return " gpu_mhz=" + std::to_string(std::atoll(read_line((g_devfreq + "/cur_freq").c_str()).c_str()) / 1000000);
}
static void gl_check(const char* where) {
  for (int i = 0; i < 8; ++i) {
    const GLenum e = g.GetError();
    if (!e) return;
    std::printf("GLERROR %s 0x%04x\n", where, e);
  }
}

struct Stat { double mean = 0, p50 = 0, p95 = 0, max = 0; int n = 0; };
static Stat stat_of(std::vector<double> v) {
  Stat s;
  if (v.empty()) return s;
  std::sort(v.begin(), v.end());
  for (double d : v) s.mean += d;
  s.n = (int)v.size(); s.mean /= s.n; s.p50 = v[v.size() / 2]; s.p95 = v[std::min(v.size() - 1, v.size() * 95 / 100)]; s.max = v.back();
  return s;
}
static int g_frames = 48;
static double g_cap_ms = 700;                    // at most this long for the waited-for frames of one line, and as many again in one flow
static double g_deadline = 1e18;                 // --budget: what is not measured by then is left out and says so
static bool late(const std::string& name) {
  if (now_ms() < g_deadline) return false;
  std::printf("SKIPPED %s (out of time)\n", name.c_str());
  return true;
}
// One frame at a time with glFinish, then the same frames in one flow.
static void bench(const std::string& name, const std::function<void(int)>& frame, int frames = 0) {
  if (late(name)) return;
  const int N = frames ? frames : g_frames;
  for (int i = 0; i < 3; ++i) frame(i);
  g3.Finish();
  std::vector<double> t;
  const double t0 = now_ms();
  for (int i = 0; i < N && now_ms() - t0 < g_cap_ms; ++i) {
    const double a = now_ms();
    frame(i);
    g3.Finish();
    t.push_back(now_ms() - a);
  }
  const Stat s = stat_of(t);
  const double f0 = now_ms();
  for (int i = 0; i < s.n; ++i) { frame(i); g3.Flush(); }
  g3.Finish();
  const double flow = (now_ms() - f0) / std::max(1, s.n);
  std::printf("TIME %-28s finish mean=%.2f p50=%.2f p95=%.2f max=%.2f  flow=%.2f ms  n=%d%s\n", name.c_str(), s.mean, s.p50, s.p95, s.max, flow, s.n, mhz().c_str());
  std::fflush(stdout);
  gl_check(name.c_str());
}

// ------------------------------------------------------------------ programs, textures, targets
static double g_compile_ms = 0;
static GLuint shader(GLenum type, const std::string& src) {
  const GLuint s = g.CreateShader(type);
  const char* p = src.c_str();
  g.ShaderSource(s, 1, &p, nullptr);
  g.CompileShader(s);
  GLint ok = 0;
  g.GetShaderiv(s, 0x8B81, &ok);
  if (!ok) { char log[4096] = {}; g.GetShaderInfoLog(s, sizeof log - 1, nullptr, log); std::printf("COMPILE FAILED\n%s\n", log); std::exit(3); }
  return s;
}
static GLuint program(const std::string& fs) {
  const double t0 = now_ms();
  const GLuint v = shader(0x8B31, kVS3), f = shader(0x8B30, fs), p = g.CreateProgram();
  g.AttachShader(p, v); g.AttachShader(p, f);
  g.BindAttribLocation(p, 0, "a_pos");
  g3.ProgramParameteri(p, PROGBIN_HINT, 1);
  g.LinkProgram(p);
  GLint ok = 0;
  g.GetProgramiv(p, 0x8B82, &ok);
  if (!ok) { char log[4096] = {}; g.GetProgramInfoLog(p, sizeof log - 1, nullptr, log); std::printf("LINK FAILED\n%s\n", log); std::exit(3); }
  g.DeleteShader(v); g.DeleteShader(f);
  g_compile_ms = now_ms() - t0;
  return p;
}
static std::string voxel_src(int dist, bool skip, bool atlas) {
  return "#version 300 es\n#define DIST_MAX " + std::to_string(dist) + "\n#define SKIP " + (skip ? "1" : "0") + "\n#define ATLAS " + (atlas ? "1" : "0") + "\n" + kVoxel;
}
static void params(GLenum target) {
  for (GLenum p : {0x2801u, 0x2800u}) g.TexParameteri(target, p, 0x2600);
  for (GLenum p : {0x2802u, 0x2803u}) g.TexParameteri(target, p, 0x812F);
  if (target == T3D) g.TexParameteri(target, 0x8072, 0x812F);
}
static GLuint tex2(GLenum ifmt, int w, int h, GLenum fmt, const void* d) {
  GLuint t = 0;
  g.GenTextures(1, &t); g.ActiveTexture(0x84C0); g.BindTexture(T2D, t); params(T2D);
  g.PixelStorei(0x0CF5, 1);
  g.TexImage2D(T2D, 0, (GLint)ifmt, w, h, 0, fmt, UBYTE, d);
  return t;
}
static GLuint tex3(int w, int h, int d, const void* p) {
  GLuint t = 0;
  g.GenTextures(1, &t); g.ActiveTexture(0x84C0); g.BindTexture(T3D, t); params(T3D);
  g.PixelStorei(0x0CF5, 1);
  g3.TexImage3D(T3D, 0, (GLint)R8UI, w, h, d, 0, RED_INTEGER, UBYTE, p);
  return t;
}
struct Fbo { GLuint fbo = 0, tex = 0, tex1 = 0; int w = 0, h = 0; };
static Fbo target(int w, int h, bool two = false) {
  Fbo f;
  f.w = w; f.h = h;
  f.tex = two ? tex2(R8, w, h, RED, nullptr) : tex2(RG8, w, h, RG, nullptr);
  if (two) f.tex1 = tex2(R8, w, h, RED, nullptr);
  g.GenFramebuffers(1, &f.fbo);
  g.BindFramebuffer(FB, f.fbo);
  g.FramebufferTexture2D(FB, CA0, T2D, f.tex, 0);
  if (two) { g.FramebufferTexture2D(FB, CA0 + 1, T2D, f.tex1, 0); const GLenum b[2] = {CA0, CA0 + 1}; g3.DrawBuffers(2, b); }
  if (g.CheckFramebufferStatus(FB) != 0x8CD5) std::printf("FBO INCOMPLETE %dx%d two=%d\n", w, h, two);
  return f;
}
static GLuint g_quad = 0;
static void quad() {
  g.BindBuffer(0x8892, g_quad); g.EnableVertexAttribArray(0); g.VertexAttribPointer(0, 2, 0x1406, 0, 0, nullptr);
  g.DrawArrays(5, 0, 4);
}
static void into(const Fbo& f) { g.BindFramebuffer(FB, f.fbo); g.Viewport(0, 0, f.w, f.h); g.Clear(0x4000); }

// ------------------------------------------------------------------ the voxel picture
static World g_tile, g_world;
static std::vector<uint8_t> g_brick;
static GLuint t_world, t_atlas, t_brick, t_tex, t_blk, t_lut;
struct VoxProg {
  GLuint id = 0; bool atlas = false;
  GLint size, dim, eye, f, r, u, dist;
};
static VoxProg vox_prog(int dist, bool skip, bool atlas) {
  VoxProg v;
  v.id = program(voxel_src(dist, skip, atlas));
  v.atlas = atlas;
  g.UseProgram(v.id);
  auto U = [&](const char* n) { return g.GetUniformLocation(v.id, n); };
  g.Uniform1i(U("u_world"), 1); g.Uniform1i(U("u_brick"), 2); g.Uniform1i(U("u_tex"), 3); g.Uniform1i(U("u_blk"), 4); g.Uniform1i(U("u_lut"), 5);
  v.size = U("u_size"); v.dim = U("u_dim"); v.eye = U("u_eye"); v.f = U("u_f"); v.r = U("u_r"); v.u = U("u_u"); v.dist = U("u_dist");
  g3.Uniform3i(v.dim, g_world.sx, g_world.sy, g_world.sz);
  return v;
}
static void bind_at(int unit, GLenum target, GLuint t) { g.ActiveTexture(0x84C0 + (GLenum)unit); g.BindTexture(target, t); }
static void draw_voxel(const VoxProg& v, const Fbo& f, const Cam& c, double dist, bool clear = true) {
  if (clear) into(f);
  g.UseProgram(v.id);
  bind_at(1, v.atlas ? T2D : T3D, v.atlas ? t_atlas : t_world);
  bind_at(2, T3D, t_brick); bind_at(3, T2D, t_tex); bind_at(4, T2D, t_blk); bind_at(5, T2D, t_lut);
  const double k = 2 * 3.14159265358979323846 / 1024;
  const double sy = std::sin(c.yaw * k), cy = std::cos(c.yaw * k), sp = std::sin(c.pitch * k), cp = std::cos(c.pitch * k);
  const double ox = g_world.sx > 64 ? 128 : 0, oz = g_world.sz > 64 ? 128 : 0;   // the middle copy of the tile
  g.Uniform2f(v.size, (float)f.w, (float)f.h);
  g3.Uniform3f(v.eye, (float)(c.x + ox), (float)c.y, (float)(c.z + oz));
  g3.Uniform3f(v.f, (float)(sy * cp), (float)sp, (float)(cy * cp));
  g3.Uniform3f(v.r, (float)cy, 0, (float)-sy);
  g3.Uniform3f(v.u, (float)(-sy * sp), (float)cp, (float)(-cy * sp));
  g.Uniform1f(v.dist, (float)dist);
  quad();
}
static Cam path_cam(int i) { return cam_path(g_tile, (i * 16 + 5) % 768); }   // 48 frames visit the six stations of the flythrough

// ------------------------------------------------------------------ main
static bool want(const std::string& only, const char* s) { return only.empty() || ("," + only + ",").find("," + std::string(s) + ",") != std::string::npos; }
static const uint8_t kPal[64] = {0x0b, 0x0e, 0x14, 255, 0x15, 0x1b, 0x27, 255, 0x21, 0x2a, 0x3a, 255, 0x32, 0x3e, 0x53, 255, 0x4b, 0x5a, 0x70, 255, 0x71, 0x81,
                                 0x9a, 255, 0xa5, 0xb2, 0xc4, 255, 0xdd, 0xe5, 0xee, 255, 0x3e, 0x13, 0x16, 255, 0x8e, 0x1d, 0x19, 255, 0xd4, 0x40, 0x1c, 255,
                                 0xf4, 0x7b, 0x1b, 255, 0xff, 0xb5, 0x3d, 255, 0xff, 0xe3, 0x8b, 255, 0xff, 0xf8, 0xe7, 255, 0x4b, 0x9b, 0xc9, 255};
static std::vector<uint8_t> read_px(const Fbo& f) {
  std::vector<uint8_t> v((size_t)f.w * f.h * 4);
  g.BindFramebuffer(FB, f.fbo);
  g.PixelStorei(0x0D05, 1);
  g.ReadPixels(0, 0, f.w, f.h, 0x1908, UBYTE, v.data());
  return v;
}

int main(int argc, char** argv) {
  bool window = false;
  double budget = 0;
  std::string ref, wref, ppm, only, data, round2;
  int win_w = 720, win_h = 720;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--window") window = true;
    else if (a == "--ref") ref = next();
    else if (a == "--write-ref") wref = next();
    else if (a == "--ppm") ppm = next();
    else if (a == "--frames") g_frames = std::max(4, std::atoi(next().c_str()));
    else if (a == "--only") only = next();
    else if (a == "--round2") round2 = "1";
    else if (a == "--dump-data") data = next();
    else if (a == "--budget") budget = std::atof(next().c_str());
    else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &win_w, &win_h);
    else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
  }
  const double start = now_ms();
  if (budget > 0) g_deadline = start + budget * 1000;
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("FAIL SDL_Init: %s\n", SDL_GetError()); return 1; }
  SDL_version sv;
  SDL_GetVersion(&sv);
  std::printf("INFO sdl=%d.%d.%d video=%s\n", sv.major, sv.minor, sv.patch, SDL_GetCurrentVideoDriver());
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8); SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8); SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
  SDL_Window* win = SDL_CreateWindow("gpu_proof", 0, 0, win_w, win_h, SDL_WINDOW_OPENGL | (window ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
  if (!win) { std::printf("FAIL window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(win);
  if (!ctx) { std::printf("FAIL ES 3.0 context: %s\n", SDL_GetError()); return 1; }
  SDL_GL_MakeCurrent(win, ctx);
  SDL_GL_GetDrawableSize(win, &win_w, &win_h);
  auto get = [](const char* n, void*) -> void* { return SDL_GL_GetProcAddress(n); };
  std::string missing;
  if (!g.load(get, nullptr, missing)) { std::printf("FAIL missing GLES2: %s\n", missing.c_str()); return 1; }
#define L(name, ret, args)                                                                  \
  g3.name = reinterpret_cast<ret(EMBER_GLAPI*) args>(SDL_GL_GetProcAddress("gl" #name));    \
  if (!g3.name) { std::printf("FAIL missing gl" #name "\n"); return 1; }
  GL3_FUNCS(L)
#undef L
  auto S = [](GLenum e) { const uint8_t* p = g.GetString(e); return std::string(p ? (const char*)p : "?"); };
  auto I = [](GLenum e) { GLint v = 0; g.GetIntegerv(e, &v); return v; };
  for (const char* d : {"/sys/class/devfreq/ff400000.gpu", "/sys/class/devfreq/gpu", "/sys/devices/platform/ff400000.gpu/devfreq/ff400000.gpu"})
    if (g_devfreq.empty() && !read_line((std::string(d) + "/cur_freq").c_str()).empty()) g_devfreq = d;
  std::printf("INFO renderer=%s\nINFO version=%s\nINFO glsl=%s\nINFO drawable=%dx%d\n", S(0x1F01).c_str(), S(0x1F02).c_str(), S(0x8B8C).c_str(), win_w, win_h);
  std::printf("INFO max_texture=%d max_3d=%d max_layers=%d frag_uniform_vectors=%d frag_units=%d draw_buffers=%d ubo_size=%d program_binaries=%d\n", I(0x0D33), I(0x8073), I(0x88FF),
              I(0x8DFD), I(0x8872), I(0x8824), I(0x8A30), I(NPROGBIN));
  for (int i = 0; i < I(0x821D); ++i) std::printf("%s%s", i ? " " : "INFO gl_extensions ", (const char*)g3.GetStringi(0x1F03, (GLuint)i));
  std::printf("\n");
  typedef void* (*GetDpy)(void);
  typedef const char* (*QueryStr)(void*, int);
  GetDpy gd = (GetDpy)SDL_GL_GetProcAddress("eglGetCurrentDisplay");
  QueryStr qs = (QueryStr)SDL_GL_GetProcAddress("eglQueryString");
  if (gd && qs && gd()) std::printf("INFO egl_vendor=%s egl_version=%s\nINFO egl_extensions %s\n", qs(gd(), 0x3053), qs(gd(), 0x3054), qs(gd(), 0x3055));
  if (!g_devfreq.empty()) std::printf("INFO devfreq=%s governor=%s available=%s\n", g_devfreq.c_str(), read_line((g_devfreq + "/governor").c_str()).c_str(), read_line((g_devfreq + "/available_frequencies").c_str()).c_str());

  for (GLenum c : {0x0BD0u, 0x0BE2u, 0x0B71u, 0x0C11u, 0x0B44u}) g.Disable(c);
  g.GenBuffers(1, &g_quad);
  g.BindBuffer(0x8892, g_quad);
  const float q[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
  g.BufferData(0x8892, sizeof q, q, 0x88E4);

  // ---- the world: the spike's 64 x 32 x 64 tile 16 times over, 256 x 64 x 256 cells (4 MB), lit
  g_tile = spike_world();
  std::printf("INFO tile_fnv=%u\n", world_fnv(g_tile));
  double t0 = now_ms();
  g_world = lit_world(g_tile, 256, 64, 256);
  g_brick = bricks(g_world);
  std::printf("INFO world=256x64x256 made_ms=%.0f\n", now_ms() - t0);
  const Tables T = tables();
  if (!data.empty()) {                           // for web_proof.cjs: the same bytes in a browser
    auto put = [&](const char* n, const void* p, size_t len) { if (FILE* f = std::fopen((data + "/" + n).c_str(), "wb")) { std::fwrite(p, 1, len, f); std::fclose(f); } };
    put("world.bin", g_world.c.data(), g_world.c.size()); put("brick.bin", g_brick.data(), g_brick.size());
    put("tex.bin", T.tex, sizeof T.tex); put("blk.bin", T.blk, sizeof T.blk); put("lut.bin", T.lut, sizeof T.lut);
    std::string j = "[";
    for (int v = 0; v < 12 + 48; ++v) {
      const Cam c = v < 6 ? view_at(g_tile, v) : (v < 12 ? cam_path(g_tile, (v - 6) * 128 + 60) : path_cam(v - 12));
      char b[200];
      std::snprintf(b, sizeof b, "%s[%.9g,%.9g,%.9g,%.9g,%.9g]", v ? "," : "", c.x + 128, c.y, c.z + 128, c.yaw, c.pitch);
      j += b;
    }
    j += "]";
    put("cams.json", j.data(), j.size());
    put("voxel.frag", kVoxel, sizeof kVoxel - 1);
  }
  t_world = tex3(64, 256, 256, g_world.c.data());
  t_brick = tex3(16, 64, 64, g_brick.data());
  t_atlas = tex2(R8UI, 4096, 1024, RED_INTEGER, g_world.c.data());
  t_tex = tex2(R8UI, 256, 24, RED_INTEGER, T.tex);
  t_blk = tex2(R8UI, 64, 4, RED_INTEGER, nullptr);
  {
    // u_blk is addressed (id, face)
    g.TexSubImage2D(T2D, 0, 0, 0, 64, 4, RED_INTEGER, UBYTE, T.blk);
  }
  t_lut = tex2(R8UI, 128, 1, RED_INTEGER, T.lut);
  gl_check("textures");

  // ---- programs
  const int dists[4] = {16, 24, 32, 48};
  VoxProg vp[4][2], va;
  double csum = 0;
  for (int i = 0; i < 4; ++i) for (int s = 0; s < 2; ++s) { vp[i][s] = vox_prog(dists[i], s == 1, false); std::printf("COMPILE voxel dist=%d skip=%d %.1f ms\n", dists[i], s, g_compile_ms); csum += g_compile_ms; }
  va = vox_prog(24, false, true);
  std::printf("COMPILE voxel dist=24 atlas %.1f ms\n", g_compile_ms);
  const GLuint plasma = program(kPlasma);
  std::printf("COMPILE plasma %.1f ms\n", g_compile_ms);
  const GLuint merge = program(kMerge);
  std::printf("COMPILE merge %.1f ms\n", g_compile_ms);
  if (want(only, "compile")) {
    vox_prog(dists[1], true, false);
    std::printf("COMPILE voxel dist=24 skip=1, the same text again %.1f ms\n", g_compile_ms);
    GLint len = 0;
    if (I(NPROGBIN) > 0) g.GetProgramiv(vp[1][1].id, PROGBIN_LEN, &len);
    if (len > 0) {
      std::vector<uint8_t> bin((size_t)len);
      GLenum fmt = 0;
      GLsizei got = 0;
      double a = now_ms();
      g3.GetProgramBinary(vp[1][1].id, len, &got, &fmt, bin.data());
      const double save = now_ms() - a;
      const GLuint p = g.CreateProgram();
      a = now_ms();
      g3.ProgramBinary(p, fmt, bin.data(), got);
      GLint ok = 0;
      g.GetProgramiv(p, 0x8B82, &ok);
      std::printf("BINARY bytes=%d format=0x%x save=%.2f ms load=%.2f ms ok=%d\n", got, fmt, save, now_ms() - a, ok);
    } else std::printf("BINARY none\n");
    gl_check("compile");
  }

  Fbo f72 = target(160, 72), f144 = target(160, 144), f288 = target(320, 288), merged = target(160, 144, true);
  Fbo out;                                      // an RGBA8 stand-in for the window
  out.w = win_w; out.h = win_h; out.tex = tex2(0x8058, win_w, win_h, 0x1908, nullptr);
  g.GenFramebuffers(1, &out.fbo); g.BindFramebuffer(FB, out.fbo); g.FramebufferTexture2D(FB, CA0, T2D, out.tex, 0);
  gl_check("targets");

  if (want(only, "voxel")) {
    const Fbo* fs[3] = {&f72, &f144, &f288};
    for (const Fbo* f : fs) for (int i = 0; i < 4; ++i) for (int s = 0; s < 2; ++s) {
      char n[64];
      std::snprintf(n, sizeof n, "voxel %dx%d d%d%s", f->w, f->h, dists[i], s ? " skip" : "");
      bench(n, [&](int k) { draw_voxel(vp[i][s], *f, path_cam(k), dists[i]); });
    }
    bench("voxel 160x144 d24 atlas", [&](int k) { draw_voxel(va, f144, path_cam(k), 24); });
    // the dearest of the 48 places, one line each for the plain and the skipping shader
    for (int s = 0; s < 2; ++s) {
      double worst = 0; int at = 0;
      for (int k = 0; k < 48; ++k) { g3.Finish(); const double a = now_ms(); draw_voxel(vp[1][s], f144, path_cam(k), 24); g3.Finish(); const double d = now_ms() - a; if (d > worst) { worst = d; at = k; } }
      std::printf("WORST voxel 160x144 d24%s place=%d %.2f ms\n", s ? " skip" : "", at, worst);
    }
  }

  const GLint pl_t = g.GetUniformLocation(plasma, "u_t");
  auto draw_plasma = [&](const Fbo& f, int k) { into(f); g.UseProgram(plasma); g.Uniform1f(pl_t, (float)k * 0.05f); quad(); };
  if (want(only, "probe")) {
    bench("empty pass 160x144", [&](int) { into(f144); });
    bench("plasma 160x144", [&](int k) { draw_plasma(f144, k); });
    const char* names[6] = {"float mul-add", "sin", "int hash", "fetch 3D near", "fetch 2D near", "fetch 3D far"};
    for (int p = 0; p < 6; ++p) {
      const int iters = 128;
      const GLuint id = program("#version 300 es\n#define PROBE " + std::to_string(p) + "\n#define ITER " + std::to_string(iters) + "\n" + kProbe);
      g.UseProgram(id);
      g.Uniform1i(g.GetUniformLocation(id, "u_world"), 1); g.Uniform1i(g.GetUniformLocation(id, "u_tex"), 3);
      g.Uniform1f(g.GetUniformLocation(id, "u_a"), 0.999f); g.Uniform1f(g.GetUniformLocation(id, "u_b"), 0.013f);
      bind_at(1, T3D, t_world); bind_at(3, T2D, t_tex);
      std::vector<double> t;
      for (int i = 0; i < 12; ++i) { g3.Finish(); const double a = now_ms(); into(f144); g.UseProgram(id); quad(); g3.Finish(); t.push_back(now_ms() - a); }
      const Stat s = stat_of(t);
      std::printf("PROBE %-14s %d times a pixel, 160x144: %.2f ms = %.3f ns each%s\n", names[p], iters, s.p50, s.p50 * 1e6 / (160.0 * 144 * iters), mhz().c_str());
      g.DeleteProgram(id);
    }
    gl_check("probe");
  }

  // ---- the console's own screen pipeline, with the merged picture in place of its uploads
  static ember::display::gl::Gles2 g_real = g;
  DisplayGl dg;
  std::string err;
  if (!dg.init(g, err)) { std::printf("FAIL DisplayGl: %s\n", err.c_str()); return 1; }
  dg.set_palette(kPal);
  dg.set_look(kPresets[kDefaultPreset], 0);
  const int scale = std::max(1, std::min(win_w / 160, win_h / 144));
  dg.ensure_composite(scale);
  static std::vector<uint8_t> fb(160 * 144, 16), lp(160 * 144, 255);     // the cart's picture: a hole where the shader shows, a HUD on top
  for (int y = 130; y < 142; ++y) for (int x = 4; x < 156; ++x) fb[(size_t)y * 160 + x] = (uint8_t)((x / 12) & 15);
  const GLuint t_fb = tex2(R8, 160, 144, RED, fb.data()), t_lp = tex2(R8, 160, 144, RED, lp.data());
  const unsigned own_idx = dg.t_idx_, own_lvl = dg.t_lvl_;
  g.UseProgram(merge);
  g.Uniform1i(g.GetUniformLocation(merge, "u_fb"), 0); g.Uniform1i(g.GetUniformLocation(merge, "u_lp"), 1); g.Uniform1i(g.GetUniformLocation(merge, "u_sh"), 2);
  const GLint m_scale = g.GetUniformLocation(merge, "u_scale");
  auto upload = [&](int k) {
    lp[(size_t)(k % 100) * 160 + 3] ^= 1;          // a different picture each frame, so no driver can skip it
    g.PixelStorei(0x0CF5, 1);
    bind_at(0, T2D, t_fb); g.TexSubImage2D(T2D, 0, 0, 0, 160, 144, RED, UBYTE, fb.data());
    bind_at(1, T2D, t_lp); g.TexSubImage2D(T2D, 0, 0, 0, 160, 144, RED, UBYTE, lp.data());
  };
  auto do_merge = [&](const Fbo& sh) {
    into(merged); g.UseProgram(merge);
    bind_at(0, T2D, t_fb); bind_at(1, T2D, t_lp); bind_at(2, T2D, sh.tex);
    g.Uniform2f(m_scale, sh.w / 160.0f, sh.h / 144.0f);
    quad();
  };
  auto look = [&]() {                            // P1..P6 on the merged textures: DisplayGl's own two uploads are switched off
    static auto none = [](GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*) {};
    dg.g_.TexSubImage2D = +none;
    dg.t_idx_ = merged.tex; dg.t_lvl_ = merged.tex1;
    DrawState st;
    st.plane = true; st.s = scale;
    dg.draw(st, fb.data(), lp.data());
    dg.t_idx_ = own_idx; dg.t_lvl_ = own_lvl;
    dg.g_.TexSubImage2D = g_real.TexSubImage2D;
  };
  const int cw = 160 * scale, ch = 144 * scale, cx = (win_w - cw) / 2, cy = (win_h - ch) / 2;
  auto today = [&](unsigned fbo) {               // what a frame costs now, without a shader
    DrawState st;
    st.plane = true; st.s = scale;
    dg.draw(st, fb.data(), lp.data());
    dg.present(fbo, win_w, win_h, cx, cy, cw, ch, true);
  };
  if (want(only, "pipe")) {
    std::printf("INFO look=soft scale=%d composite=%dx%d window=%dx%d\n", scale, cw, ch, win_w, win_h);
    bench("upload fb + light", [&](int k) { upload(k); });
    bench("upload + merge", [&](int k) { upload(k); do_merge(f144); });
    bench("look + present (today)", [&](int) { today(out.fbo); });
    bench("upload+merge+look+present", [&](int k) { upload(k); do_merge(f144); look(); dg.present(out.fbo, win_w, win_h, cx, cy, cw, ch, true); });
    bench("whole frame plasma 144", [&](int k) { draw_plasma(f144, k); upload(k); do_merge(f144); look(); dg.present(out.fbo, win_w, win_h, cx, cy, cw, ch, true); });
    bench("whole frame voxel 144 d24s", [&](int k) { draw_voxel(vp[1][1], f144, path_cam(k), 24); upload(k); do_merge(f144); look(); dg.present(out.fbo, win_w, win_h, cx, cy, cw, ch, true); });
    bench("whole frame voxel 72 d24s", [&](int k) { draw_voxel(vp[1][1], f72, path_cam(k), 24); upload(k); do_merge(f72); look(); dg.present(out.fbo, win_w, win_h, cx, cy, cw, ch, true); });
  }

  // ---- changing the world while frames are in flight (at most two, as with a real display)
  if (want(only, "update")) {
    std::vector<uint8_t> box(256 * 256 * 64, 0x87);
    GLuint layer_fbo = 0;
    g.GenFramebuffers(1, &layer_fbo);
    int way = 0;
    auto change = [&](int k) {
      const int x = 100 + k % 50, y = 20, z = 130;
      g.PixelStorei(0x0CF5, 1);
      auto sub3 = [&](int cx, int cy, int cz, int nx, int ny, int nz) { bind_at(1, T3D, t_world); g3.TexSubImage3D(T3D, 0, cy, cz, cx, ny, nz, nx, RED_INTEGER, UBYTE, box.data()); };
      switch (way) {
        case 1: sub3(x, y, z, 1, 1, 1); break;
        case 2: sub3(x, y, z, 29, 29, 29); break;
        case 3: sub3(x & ~15, 0, z & ~15, 16, 64, 16); break;
        case 4: { bind_at(1, T3D, t_world); g3.TexSubImage3D(T3D, 0, 0, 0, 0, 64, 256, 256, RED_INTEGER, UBYTE, g_world.c.data()); break; }
        case 5: { const uint8_t v = 0x87; const int i = (x * 256 + z) * 64 + y; bind_at(1, T2D, t_atlas); g.TexSubImage2D(T2D, 0, i & 4095, i >> 12, 1, 1, RED_INTEGER, UBYTE, &v); break; }
        case 6: {                                  // one cell painted by the GPU: a scissored clear of one layer
          const GLuint v[4] = {0x87, 0, 0, 0};
          g.BindFramebuffer(FB, layer_fbo);
          g3.FramebufferTextureLayer(FB, CA0, t_world, 0, x);
          g3.Enable(SCISSOR); g3.Scissor(y, z, 1, 1); g3.ClearBufferuiv(COLOR, 0, v); g.Disable(SCISSOR);
          break;
        }
        case 7: { bind_at(1, T2D, t_atlas); g.TexSubImage2D(T2D, 0, 0, 0, 4096, 1024, RED_INTEGER, UBYTE, g_world.c.data()); break; }
        default: break;
      }
    };
    const char* names[8] = {"nothing", "1 cell", "29x29x29 (a lamp)", "16x64x16 (a chunk)", "the whole 4 MB", "1 cell, 2D atlas", "1 cell, painted", "the whole 4 MB, 2D atlas"};
    for (way = 0; way < 8; ++way) {
      if (late(names[way])) continue;
      const bool atlas = way == 5 || way == 7;
      const int N = way == 4 || way == 7 ? 12 : 40;
      std::vector<double> call, frame;
      void* fence[2] = {nullptr, nullptr};
      g3.Finish();
      double last = now_ms(), begin = last;
      for (int k = 0; k < N; ++k) {
        void*& f = fence[k & 1];
        if (f) { g3.ClientWaitSync(f, 1, 1000000000ull); g3.DeleteSync(f); f = nullptr; }
        const double a = now_ms();
        change(k);
        call.push_back(now_ms() - a);
        draw_voxel(atlas ? va : vp[1][0], f144, path_cam(k), 24);
        f = g3.FenceSync(SYNC_DONE, 0);
        g3.Flush();
        const double b = now_ms();
        frame.push_back(b - last);
        last = b;
      }
      g3.Finish();
      const double all = (now_ms() - begin) / N;
      for (void*& f : fence) if (f) { g3.DeleteSync(f); f = nullptr; }
      const Stat c = stat_of(call), fr = stat_of(frame);
      std::printf("UPDATE %-26s call p50=%.3f max=%.3f ms  frame mean=%.2f p95=%.2f max=%.2f ms  n=%d%s\n", names[way], c.p50, c.max, all, fr.p95, fr.max, N, mhz().c_str());
      std::fflush(stdout);
      gl_check(names[way]);
    }
    g.PixelStorei(0x0CF5, 1);                     // the world as it was
    bind_at(1, T3D, t_world); g3.TexSubImage3D(T3D, 0, 0, 0, 0, 64, 256, 256, RED_INTEGER, UBYTE, g_world.c.data());
    bind_at(1, T2D, t_atlas); g.TexSubImage2D(T2D, 0, 0, 0, 4096, 1024, RED_INTEGER, UBYTE, g_world.c.data());
    g3.Finish();
  }

  // ---- the pictures, against the ones made on the PC
  if (want(only, "pictures")) {
    static uint8_t lut[kLutBytes];               // the console's own colours at every brightness
    build_lut(kPal, kPresets[kDefaultPreset], 0, lut);
    if (!ppm.empty())                              // the spike's own size, for a comparison with its CPU renderer
      for (int v = 0; v < 6; ++v) {
        draw_voxel(vp[0][0], f72, view_at(g_tile, v), 16);
        const std::vector<uint8_t> px = read_px(f72);
        if (FILE* f = std::fopen((ppm + "/small" + std::to_string(v) + ".bin").c_str(), "wb")) {
          for (int i = 0; i < 160 * 72; ++i) { std::fputc(px[i * 4], f); std::fputc(px[i * 4 + 1], f); }
          std::fclose(f);
        }
      }
    for (int v = 0; v < 12; ++v) {
      const Cam c = v < 6 ? view_at(g_tile, v) : cam_path(g_tile, (v - 6) * 128 + 60);
      for (int s = 0; s < 2; ++s) {
        draw_voxel(vp[v < 6 ? 0 : 2][s], f144, c, v < 6 ? 16 : 32);
        const std::vector<uint8_t> px = read_px(f144);
        std::vector<uint8_t> two(160 * 144 * 2);
        for (int i = 0; i < 160 * 144; ++i) { two[i * 2] = px[i * 4]; two[i * 2 + 1] = px[i * 4 + 1]; }
        char name[64];
        std::snprintf(name, sizeof name, "/view%02d.bin", v);
        if (s == 0 && !wref.empty()) { FILE* f = std::fopen((wref + name).c_str(), "wb"); if (f) { std::fwrite(two.data(), 1, two.size(), f); std::fclose(f); } }
        if (s == 0 && !ppm.empty()) {
          std::snprintf(name, sizeof name, "/view%02d.ppm", v);
          FILE* f = std::fopen((ppm + name).c_str(), "wb");
          if (f) {
            std::fprintf(f, "P6\n160 144\n255\n");
            for (int i = 0; i < 160 * 144; ++i) for (int k = 0; k < 3; ++k) std::fputc(lut[(std::min<int>(two[i * 2 + 1], 100) * 16 + (two[i * 2] & 15)) * 4 + k], f);
            std::fclose(f);
          }
        }
        static std::vector<uint8_t> plain;
        if (s == 0) plain = two;
        std::vector<uint8_t> want_px = plain;
        const char* against = "the plain shader";
        if (s == 0) {
          want_px.clear();
          std::snprintf(name, sizeof name, "/view%02d.bin", v);
          if (!ref.empty()) if (FILE* f = std::fopen((ref + name).c_str(), "rb")) { want_px.resize(two.size()); if (std::fread(want_px.data(), 1, two.size(), f) != two.size()) want_px.clear(); std::fclose(f); }
          against = "the PC's picture";
        }
        if (want_px.empty()) continue;
        int colour = 0, light = 0, big = 0;
        for (size_t i = 0; i < two.size(); i += 2) { if (two[i] != want_px[i]) ++colour; const int d = std::abs(two[i + 1] - want_px[i + 1]); if (d) ++light; if (d > 1) ++big; }
        std::printf("PICTURE view=%d %s against %s: colour differs in %d of 23040 pixels, brightness in %d (by more than 1 in %d)\n", v, s ? "skip" : "plain", against, colour, light, big);
      }
    }
    gl_check("pictures");
  }

  // ---- on the real screen, with vsync
  if (window && want(only, "screen")) {
    int hz = 0;
    SDL_DisplayMode dm;
    if (SDL_GetCurrentDisplayMode(0, &dm) == 0) hz = dm.refresh_rate;
    struct Case { const char* name; int size, d, skip, swap; };
    const Case cases[] = {{"today, no shader", 0, 0, 0, 1}, {"plasma 160x144", 1, 0, 0, 1}, {"voxel 160x72 d24 skip", 2, 1, 1, 1}, {"voxel 160x144 d24 skip", 3, 1, 1, 1}, {"voxel 160x144 d24", 3, 1, 0, 1},
                          {"voxel 160x144 d48 skip", 3, 3, 1, 1}, {"voxel 320x288 d24 skip", 4, 1, 1, 1}, {"voxel 160x144 d24 skip, no vsync", 3, 1, 1, 0}};
    for (const Case& c : cases) {
      if (late(c.name)) continue;
      const int sw = SDL_GL_SetSwapInterval(c.swap);
      std::vector<double> iv, cpu;
      double last = 0;
      const double until = now_ms() + 2600;
      int k = 0;
      while (now_ms() < until) {
        const double a = now_ms();
        if (c.size == 0) today(0);
        else {
          const Fbo& f = c.size == 2 ? f72 : (c.size == 4 ? f288 : f144);
          if (c.size == 1) draw_plasma(f, k); else draw_voxel(vp[c.d][c.skip], f, cam_path(g_tile, (k * 4) % 768), dists[c.d]);
          upload(k); do_merge(f); look(); dg.present(0, win_w, win_h, cx, cy, cw, ch, true);
        }
        cpu.push_back(now_ms() - a);
        SDL_GL_SwapWindow(win);
        const double b = now_ms();
        if (k > 10) iv.push_back(b - last);
        last = b;
        ++k;
        SDL_PumpEvents();
      }
      const Stat s = stat_of(iv), cp = stat_of(cpu);
      int late = 0;
      const double period = 1000.0 / (hz > 0 ? hz : 60);
      for (double d : iv) if (d > period * 1.5) ++late;
      std::printf("SCREEN %-34s fps=%.1f interval p50=%.2f p95=%.2f max=%.2f ms late=%d/%d cpu_calls mean=%.2f p95=%.2f ms swap=%d hz=%d%s\n", c.name, s.mean > 0 ? 1000 / s.mean : 0, s.p50, s.p95, s.max, late,
                  s.n, cp.mean, cp.p95, sw, hz, mhz().c_str());
      std::fflush(stdout);
      gl_check(c.name);
    }
  }
  // ---- the same picture in bands, each its own job: how a heavy shader is kept from holding the GPU
  if (want(only, "bands")) {
    for (int bands : {1, 3, 9, 18}) {
      if (late("bands")) continue;
      std::vector<double> t, worst;
      for (int k = 0; k < 24; ++k) {
        g3.Finish();
        const double a = now_ms();
        double w = 0;
        g.BindFramebuffer(FB, f144.fbo); g.Viewport(0, 0, 160, 144); g.Clear(0x4000);
        g3.Enable(SCISSOR);
        for (int b = 0; b < bands; ++b) {
          const double c = now_ms();
          g3.Scissor(0, b * 144 / bands, 160, 144 / bands);
          draw_voxel(vp[3][0], f144, path_cam(k * 2), 48, false);
          g3.Finish();
          w = std::max(w, now_ms() - c);
        }
        g.Disable(SCISSOR);
        t.push_back(now_ms() - a); worst.push_back(w);
      }
      std::printf("BANDS %2d  whole picture mean=%.2f ms, longest band mean=%.2f ms (voxel 160x144 d48)\n", bands, stat_of(t).mean, stat_of(worst).mean);
    }
    gl_check("bands");
  }


  // ================================================================ round 2
  // Whole frames in a row with at most two in flight. One pixel of each finished frame goes to a buffer, so no driver can leave a frame
  // out. `frame` is what limits the frame rate, `cpu` the time spent inside GL calls.
  GLuint pack = 0;
  g.GenBuffers(1, &pack);
  g.BindBuffer(0x88EB, pack); g.BufferData(0x88EB, 1024, nullptr, 0x88E1); g.BindBuffer(0x88EB, 0);
  auto steady = [&](const std::string& name, const Fbo& last, const std::function<void(int)>& frame, int N = 60) {
    if (late(name)) return;
    std::vector<double> cpu, iv;
    void* fence[2] = {nullptr, nullptr};
    double prev = 0, t0 = 0;
    for (int k = 0; k < N + 8; ++k) {
      void*& f = fence[k & 1];
      if (f) { g3.ClientWaitSync(f, 1, 1000000000ull); g3.DeleteSync(f); f = nullptr; }
      const double a = now_ms();
      if (k == 8) t0 = a;
      if (k > 8) iv.push_back(a - prev);
      prev = a;
      frame(k);
      g.BindFramebuffer(FB, last.fbo);
      g.BindBuffer(0x88EB, pack);
      g.ReadPixels(k % last.w, last.h / 2, 1, 1, 0x1908, UBYTE, (void*)(size_t)((k % 200) * 4));
      g.BindBuffer(0x88EB, 0);
      f = g3.FenceSync(SYNC_DONE, 0);
      g3.Flush();
      if (k >= 8) cpu.push_back(now_ms() - a);
    }
    g3.Finish();
    const double all = (now_ms() - t0) / N;
    for (void*& f : fence) if (f) { g3.DeleteSync(f); f = nullptr; }
    const Stat c = stat_of(cpu), i = stat_of(iv);
    std::printf("STEADY %-34s frame mean=%.2f p95=%.2f max=%.2f  cpu mean=%.2f p95=%.2f max=%.2f ms  n=%d%s\n", name.c_str(), all, i.p95, i.max, c.mean, c.p95, c.max, N, mhz().c_str());
    std::fflush(stdout);
    gl_check(name.c_str());
  };

  if (!round2.empty() && want(only, "lights")) {
    enum { TOP = 1, SMOOTH = 2, SUN = 4, LAMPS = 8, LAMPRAY = 16, WATER = 32, MIRROR = 64, SKY = 128, SKIPB = 256 };
    struct LightProg { GLuint id; int flags; };
    auto lprog = [&](int flags) {
      static const char* names[9] = {"TOP", "SMOOTH", "SUN", "LAMPS", "LAMPRAY", "WATER", "MIRROR", "SKY", "SKIP"};
      std::string src = "#version 300 es\n";
      for (int i = 0; i < 9; ++i) src += std::string("#define ") + names[i] + ((flags >> i) & 1 ? " 1\n" : " 0\n");
      LightProg P = {program(src + kLight), flags};
      g.UseProgram(P.id);
      const char* tx[5] = {"u_world", "u_brick", "u_tex", "u_blk", "u_lut"};
      for (int i = 0; i < 5; ++i) g.Uniform1i(g.GetUniformLocation(P.id, tx[i]), i + 1);
      g3.Uniform3i(g.GetUniformLocation(P.id, "u_dim"), g_world.sx, g_world.sy, g_world.sz);
      return P;
    };
    int top = 0;                                 // the highest block of the world, as the console would know it
    for (int x = 0; x < 64; ++x) for (int z = 0; z < 64; ++z) for (int y = 0; y < 32; ++y) if (g_tile.c[g_tile.at(x, y, z)]) top = std::max(top, y + 1);
    std::printf("INFO highest block %d of %d\n", top, g_world.sy);
    struct Hour { const char* name; double x, y, z, day; int sky[4]; };
    static const Hour hours[3] = {{"noon", 0.45, 0.75, 0.35, 1.0, {7, 6, 15, 15}}, {"evening", 0.85, 0.26, 0.30, 0.6, {12, 11, 9, 8}}, {"night", 0.3, 0.8, 0.3, 0.0, {2, 1, 1, 0}}};
    auto draw_light = [&](const LightProg& P, const Fbo& f, const Cam& c, double dist, const Hour& h, double time) {
      into(f);
      g.UseProgram(P.id);
      bind_at(1, T3D, t_world); bind_at(2, T3D, t_brick); bind_at(3, T2D, t_tex); bind_at(4, T2D, t_blk); bind_at(5, T2D, t_lut);
      auto U = [&](const char* n) { return g.GetUniformLocation(P.id, n); };
      const double k = 2 * 3.14159265358979323846 / 1024;
      const double sy = std::sin(c.yaw * k), cy = std::cos(c.yaw * k), sp = std::sin(c.pitch * k), cp = std::cos(c.pitch * k);
      const double ex = c.x + 128, ez = c.z + 128, sl = std::sqrt(h.x * h.x + h.y * h.y + h.z * h.z);
      g.Uniform2f(U("u_size"), (float)f.w, (float)f.h);
      g3.Uniform3f(U("u_eye"), (float)ex, (float)c.y, (float)ez);
      g3.Uniform3f(U("u_f"), (float)(sy * cp), (float)sp, (float)(cy * cp)); g3.Uniform3f(U("u_r"), (float)cy, 0, (float)-sy); g3.Uniform3f(U("u_u"), (float)(-sy * sp), (float)cp, (float)(-cy * sp));
      g3.Uniform3f(U("u_sun"), (float)(h.x / sl), (float)(h.y / sl), (float)(h.z / sl));
      g.Uniform1f(U("u_dist"), (float)dist); g.Uniform1f(U("u_top"), (float)top); g.Uniform1f(U("u_day"), (float)h.day); g.Uniform1f(U("u_time"), (float)time);
      g3.Uniform4i(U("u_sky"), h.sky[0], h.sky[1], h.sky[2], h.sky[3]);
      if (P.flags & LAMPS) {                     // the eight nearest lamps, sorted out by the CPU as a game would
        static const int L5[5][3] = {{34, 11, 17}, {42, 9, 21}, {26, 12, 46}, {12, 8, 44}, {21, 0, 45}};
        std::vector<std::pair<double, std::vector<double>>> all;
        for (int tx = 0; tx < 4; ++tx) for (int tz = 0; tz < 4; ++tz) for (const auto& l : L5) {
          const double x = l[0] + tx * 64 + 0.5, y = (l[1] ? l[1] : (double)height_at(21, 45)) + 0.5, z = l[2] + tz * 64 + 0.5;
          all.push_back({(x - ex) * (x - ex) + (y - c.y) * (y - c.y) + (z - ez) * (z - ez), {x, y, z}});
        }
        std::sort(all.begin(), all.end());
        for (int i = 0; i < 8; ++i) {
          char n[16];
          std::snprintf(n, sizeof n, "u_lamp[%d]", i);
          g.Uniform4f(U(n), (float)all[(size_t)i].second[0], (float)all[(size_t)i].second[1], (float)all[(size_t)i].second[2], 0.95f);
        }
      }
      quad();
    };
    const int kAll = TOP | SMOOTH | SUN | LAMPS | WATER | SKY;
    struct V { const char* name; int flags; };
    const V vs[] = {{"as round 1", 0}, {"rays end at the top block", TOP}, {"top, smooth everywhere", TOP | SMOOTH}, {"top, sun with shadows", TOP | SUN}, {"top, 8 lamps", TOP | LAMPS}, {"top, 8 lamps, 1 casts", TOP | LAMPS | LAMPRAY},
                    {"top, water", TOP | WATER}, {"top, water that mirrors", TOP | WATER | MIRROR}, {"top, sky", TOP | SKY}, {"ALL", kAll}, {"ALL, 2 more rays", kAll | LAMPRAY | MIRROR}, {"ALL, skipping", kAll | SKIPB}};
    std::vector<LightProg> lp_;
    for (const V& v : vs) { lp_.push_back(lprog(v.flags)); std::printf("COMPILE light %-28s %.0f ms\n", v.name, g_compile_ms); }
    const LightProg &all = lp_[9], &allskip = lp_[11], &most = lp_[10];
    if (!ppm.empty()) {                          // what each one looks like
      static uint8_t lut[kLutBytes];
      build_lut(kPal, kPresets[kDefaultPreset], 0, lut);
      auto save = [&](const std::string& n) {
        const std::vector<uint8_t> px = read_px(f144);
        if (FILE* f = std::fopen((ppm + "/" + n + ".ppm").c_str(), "wb")) {
          std::fprintf(f, "P6\n160 144\n255\n");
          for (int i = 0; i < 160 * 144; ++i) std::fwrite(&lut[(std::min<int>(px[(size_t)i * 4 + 1], 100) * 16 + (px[(size_t)i * 4] & 15)) * 4], 1, 3, f);
          std::fclose(f);
        }
      };
      for (int v = 0; v < 8; ++v) {
        const Cam c = v < 6 ? view_at(g_tile, v) : cam_path(g_tile, v == 6 ? 60 : 200);
        draw_light(lp_[0], f144, c, 16, hours[0], 3); save("light_v" + std::to_string(v) + "_0_today16");
        for (int h = 0; h < 3; ++h) { draw_light(most, f144, c, 32, hours[h], 3); save("light_v" + std::to_string(v) + "_" + std::to_string(h + 1) + "_" + hours[h].name); }
      }
      for (size_t i = 0; i < lp_.size(); ++i) { draw_light(lp_[i], f144, cam_path(g_tile, 60), 32, hours[1], 3); save("light_part_" + std::to_string(i)); }
    }
    for (size_t i = 0; i < lp_.size(); ++i) bench(std::string("light d32 ") + vs[i].name, [&](int k) { draw_light(lp_[i], f144, path_cam(k), 32, hours[0], k * 0.1); });
    bench("light d32 ALL, evening", [&](int k) { draw_light(all, f144, path_cam(k), 32, hours[1], k * 0.1); });
    bench("light d32 ALL, night", [&](int k) { draw_light(all, f144, path_cam(k), 32, hours[2], k * 0.1); });
    bench("light d32 ALL, 160x72", [&](int k) { draw_light(all, f72, path_cam(k), 32, hours[0], k * 0.1); });
    for (int d : {24, 48, 64}) {
      bench("light d" + std::to_string(d) + " ALL", [&](int k) { draw_light(all, f144, path_cam(k), d, hours[0], k * 0.1); });
      bench("light d" + std::to_string(d) + " ALL, skipping", [&](int k) { draw_light(allskip, f144, path_cam(k), d, hours[0], k * 0.1); });
    }
    if (window) {                                // on the real screen with today's look, and with the cheapest one of round 2
      struct Case { const char* name; const LightProg* p; int d; };
      const Case cases[] = {{"no light, d32", &lp_[1], 32}, {"ALL, d32", &all, 32}, {"ALL, 2 more rays, d32", &most, 32}, {"ALL, skipping, d48", &allskip, 48}};
      SDL_GL_SetSwapInterval(1);
      for (const Case& c : cases) {
        if (late(c.name)) continue;
        std::vector<double> iv, cpu;
        double last_t = 0;
        const double until = now_ms() + 3200;
        for (int k = 0; now_ms() < until; ++k) {
          const double a = now_ms();
          draw_light(*c.p, f144, cam_path(g_tile, (k * 4) % 768), c.d, hours[(k / 64) % 3], k / 60.0);
          upload(k); do_merge(f144); look(); dg.present(0, win_w, win_h, cx, cy, cw, ch, true);
          cpu.push_back(now_ms() - a);
          SDL_GL_SwapWindow(win);
          const double b = now_ms();
          if (k > 10) iv.push_back(b - last_t);
          last_t = b;
          SDL_PumpEvents();
        }
        const Stat s_ = stat_of(iv), cp_ = stat_of(cpu);
        int slow = 0;
        for (double x : iv) if (x > 25) ++slow;
        std::printf("SCREEN light %-26s fps=%.1f interval p50=%.2f p95=%.2f max=%.2f ms late=%d/%d cpu_calls mean=%.2f p95=%.2f ms%s\n", c.name, s_.mean > 0 ? 1000 / s_.mean : 0, s_.p50, s_.p95, s_.max, slow, s_.n, cp_.mean, cp_.p95, mhz().c_str());
        std::fflush(stdout);
      }
    }
    gl_check("lights");
  }

  if (!round2.empty() && want(only, "copies")) {
    // The world in one texture against three copies taken in turn: a change is written to a copy when its turn comes, two frames after the
    // GPU last read it. n cells change every frame.
    std::vector<uint8_t> many(4096 * 64, 0x87);
    GLuint ring[3] = {t_atlas, 0, 0};
    for (int i = 1; i < 3; ++i) ring[i] = tex2(R8UI, 4096, 1024, RED_INTEGER, g_world.c.data());
    struct Way { const char* name; int copies, kind; };
    const Way ways[] = {{"nothing changes", 1, 0}, {"1 cell, one texture", 1, 1}, {"1 cell, three copies", 3, 1}, {"8 far cells, three copies", 3, 2},
                        {"a lamp 29^3, three copies", 3, 3}, {"16 rows of 4096, three copies", 3, 4}, {"64 rows of 4096, three copies", 3, 5}};
    for (const Way& w : ways) {
      std::vector<double> call;
      steady(std::string("copies: ") + w.name, f144, [&](int k) {
        const GLuint t = ring[k % w.copies];
        const double a = now_ms();
        g.PixelStorei(0x0CF5, 1);
        bind_at(1, T2D, t);
        auto cell_at = [&](int x, int y, int z, int ny) { const int i = (x * 256 + z) * 64 + y; g.TexSubImage2D(T2D, 0, i & 4095, i >> 12, ny, 1, RED_INTEGER, UBYTE, many.data()); };
        for (int back = 0; back < w.copies; ++back) {       // what this copy missed since its last turn
          const int c = k - back;
          if (w.kind == 1) cell_at(100 + (c + 60) % 50, 20, 130, 1);
          if (w.kind == 2) for (int j = 0; j < 8; ++j) cell_at((c * 31 + j * 37 + 400) % 256, 20, (c * 17 + j * 91 + 400) % 256, 1);
          if (w.kind == 3) for (int x = 0; x < 29; ++x) for (int z = 0; z < 29; ++z) cell_at(100 + x, 5, 100 + z + (c & 7), 29);
          if (w.kind == 4) g.TexSubImage2D(T2D, 0, 0, ((c + 64) * 16) & 1008, 4096, 16, RED_INTEGER, UBYTE, many.data());
          if (w.kind == 5) g.TexSubImage2D(T2D, 0, 0, ((c + 64) * 64) & 960, 4096, 64, RED_INTEGER, UBYTE, many.data());
        }
        if (k >= 8) call.push_back(now_ms() - a);
        const GLuint keep = t_atlas;
        t_atlas = t;
        draw_voxel(va, f144, path_cam(k), 24);
        t_atlas = keep;
      }, 90);
      const Stat c = stat_of(call);
      if (!call.empty()) std::printf("COPIES %-30s upload calls mean=%.3f p50=%.3f p95=%.3f max=%.3f ms\n", w.name, c.mean, c.p50, c.p95, c.max);
    }
    // the first upload of a grid, in slices of 256 KB
    std::vector<double> sl;
    for (int i = 0; i < 16; ++i) { const double a = now_ms(); bind_at(1, T2D, ring[2]); g.TexSubImage2D(T2D, 0, 0, i * 64, 4096, 64, RED_INTEGER, UBYTE, g_world.c.data() + i * 262144); sl.push_back(now_ms() - a); }
    std::printf("COPIES first upload in 256 KB slices, idle texture: mean=%.2f max=%.2f ms a slice\n", stat_of(sl).mean, stat_of(sl).max);
    gl_check("copies");
  }
  if (!round2.empty() && want(only, "looks")) {
    // A: today. B: the same picture with the look-ups done once a cell, and drawn straight into the window. C: every cell worked out as 2x2
    // points (corner, top edge, left edge, inside) at 320x288, then spread over the window with one fetch a pixel.
    const std::string head = "#version 300 es\nprecision highp float;\n";
    const GLuint p_cells = program(head + R"GLSL(
uniform sampler2D u_idx, u_lvl, u_lut; uniform float u_level;
layout(location = 0) out vec4 o;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  float l = floor(texelFetch(u_lvl, p, 0).r * 255.0 + 0.5);
  o = texelFetch(u_lut, ivec2(int(texelFetch(u_idx, p, 0).r * 255.0 + 0.5) & 15, int(l > 100.5 ? u_level : l)), 0);
})GLSL");
    const char* math = R"GLSL(
uniform sampler2D u_cells, u_b1, u_b2; uniform vec4 u_rect; uniform float u_s, u_gap, u_k1, u_k2, u_vig, u_gain;
layout(location = 0) out vec4 o;
vec3 shown(vec4 base, vec2 uv, vec2 edge) {
  vec3 c = base.rgb * base.rgb;
  c *= (edge.x < 0.5 ? 1.0 - u_gap : 1.0) * (edge.y < 0.5 ? 1.0 - u_gap : 1.0);
  vec3 b1 = texture(u_b1, uv).rgb, b2 = texture(u_b2, uv).rgb;
  vec3 b = min((u_k1 * b1 * b1 + u_k2 * b2 * b2) * base.a, 1.0);
  c = 1.0 - (1.0 - c) * (1.0 - b);
  vec2 d = uv - 0.5;
  return sqrt(c * (1.0 - u_vig * dot(d, d)) * u_gain);
}
)GLSL";
    const GLuint p_straight = program(head + math + R"GLSL(
void main() {
  vec2 dp = vec2(gl_FragCoord.x - u_rect.x, u_rect.y - gl_FragCoord.y), gp = dp / u_s, cell = floor(gp);
  o = vec4(shown(texelFetch(u_cells, ivec2(cell), 0), gp / vec2(160.0, 144.0), floor(dp) - cell * u_s), 1.0);
})GLSL");
    const GLuint p_points = program(head + math + R"GLSL(
void main() {
  vec2 p = floor(gl_FragCoord.xy), cell = floor(p * 0.5);
  o = vec4(shown(texelFetch(u_cells, ivec2(cell), 0), (cell + 0.5) / vec2(160.0, 144.0), p - cell * 2.0), 1.0);
})GLSL");
    const GLuint p_spread = program(head + R"GLSL(
uniform sampler2D u_points; uniform vec4 u_rect; uniform float u_s;
layout(location = 0) out vec4 o;
void main() {
  vec2 dp = vec2(gl_FragCoord.x - u_rect.x, u_rect.y - gl_FragCoord.y), cell = floor(dp / u_s);
  vec2 e = floor(dp) - cell * u_s;
  o = texelFetch(u_points, ivec2(cell) * 2 + ivec2(e.x < 0.5 ? 0 : 1, e.y < 0.5 ? 0 : 1), 0);
})GLSL");
    auto rgba = [&](int w, int h) { Fbo f; f.w = w; f.h = h; f.tex = tex2(0x8058, w, h, 0x1908, nullptr); g.GenFramebuffers(1, &f.fbo); g.BindFramebuffer(FB, f.fbo); g.FramebufferTexture2D(FB, CA0, T2D, f.tex, 0); return f; };
    const Fbo cells = rgba(160, 144), points = rgba(320, 288);
    std::vector<uint32_t> frame_px((size_t)win_w * win_h, 0xff302820u);
    dg.set_border(frame_px.data(), win_w, win_h);
    DrawState st;
    st.plane = true; st.s = scale;
    const PassPlan pl = plan_passes(st, kPresets[kDefaultPreset], 0, true);
    auto bloom = [&]() {                         // P1..P5 of DisplayGl::draw on the merged picture
      dg.bind_quad();
      g.ClearColor(0, 0, 0, 1);
      dg.bind(0, merged.tex); dg.bind(1, dg.t_lut_); dg.bind(2, merged.tex1);
      dg.into(dg.A_.fbo, 80, 72); g.UseProgram(dg.emit_.id); dg.cell_uniforms(dg.emit_, pl.u_level, pl.u_plane); g.DrawArrays(5, 0, 4);
      dg.blur(dg.A_, dg.B_, pl.blur[0]); dg.blur(dg.B_, dg.A_, pl.blur[1]);
      dg.blur(dg.A_, dg.C_, pl.blur[2]); dg.blur(dg.C_, dg.D_, pl.blur[3]);
    };
    auto cell_pass = [&]() {
      into(cells); g.UseProgram(p_cells);
      bind_at(0, T2D, merged.tex); bind_at(1, T2D, merged.tex1); bind_at(2, T2D, dg.t_lut_);
      g.Uniform1i(g.GetUniformLocation(p_cells, "u_idx"), 0); g.Uniform1i(g.GetUniformLocation(p_cells, "u_lvl"), 1); g.Uniform1i(g.GetUniformLocation(p_cells, "u_lut"), 2);
      g.Uniform1f(g.GetUniformLocation(p_cells, "u_level"), 100.0f);
      quad();
    };
    auto look_uniforms = [&](GLuint p) {
      auto U = [&](const char* n) { return g.GetUniformLocation(p, n); };
      g.UseProgram(p);
      bind_at(0, T2D, cells.tex); bind_at(3, T2D, dg.A_.tex); bind_at(4, T2D, dg.D_.tex);
      g.Uniform1i(U("u_cells"), 0); g.Uniform1i(U("u_b1"), 3); g.Uniform1i(U("u_b2"), 4);
      g.Uniform4f(U("u_rect"), (float)cx, (float)(win_h - cy), 0, 0); g.Uniform1f(U("u_s"), (float)scale);
      g.Uniform1f(U("u_gap"), (float)pl.u_gap); g.Uniform1f(U("u_k1"), (float)pl.u_k1); g.Uniform1f(U("u_k2"), (float)pl.u_k2);
      g.Uniform1f(U("u_vig"), (float)pl.u_vig); g.Uniform1f(U("u_gain"), (float)pl.u_gain);
    };
    auto border_strips = [&]() {                 // the frame, only where the screen is not
      g.BindFramebuffer(FB, out.fbo); g.Viewport(0, 0, win_w, win_h);
      g.ClearColor(11.0f / 255, 14.0f / 255, 20.0f / 255, 1); g.Clear(0x4000);
      g.UseProgram(dg.blit_.id);
      static const float flip[4] = {1, -1, 0, 1};
      g3.Enable(SCISSOR);
      const int r[4][4] = {{0, 0, win_w, win_h - cy - ch}, {0, win_h - cy, win_w, cy}, {0, win_h - cy - ch, cx, ch}, {cx + cw, win_h - cy - ch, win_w - cx - cw, ch}};
      dg.bind_quad();
      for (const auto& q4 : r) if (q4[2] > 0 && q4[3] > 0) { g3.Scissor(q4[0], q4[1], q4[2], q4[3]); dg.blit(dg.border_tex_, flip); }
      g.Disable(SCISSOR);
    };
    auto look_a = [&]() { look(); dg.present(out.fbo, win_w, win_h, cx, cy, cw, ch, true); };
    auto look_b = [&]() { bloom(); cell_pass(); border_strips(); look_uniforms(p_straight); g.Viewport(cx, win_h - cy - ch, cw, ch); quad(); };
    auto look_c = [&]() {
      bloom(); cell_pass(); into(points); look_uniforms(p_points); quad();
      border_strips(); g.UseProgram(p_spread); bind_at(0, T2D, points.tex);
      g.Uniform1i(g.GetUniformLocation(p_spread, "u_points"), 0); g.Uniform4f(g.GetUniformLocation(p_spread, "u_rect"), (float)cx, (float)(win_h - cy), 0, 0); g.Uniform1f(g.GetUniformLocation(p_spread, "u_s"), (float)scale);
      g.Viewport(cx, win_h - cy - ch, cw, ch); quad();
    };
    const std::function<void()> looks[3] = {look_a, look_b, look_c};
    const char* ln[3] = {"A today", "B once a cell, straight", "C 2x2 points a cell"};
    // the pictures first: how far B and C are from today's
    for (int v : {1, 3, 4}) {
      std::vector<uint8_t> px[3];
      draw_voxel(vp[1][1], f144, view_at(g_tile, v), 24); upload(0); do_merge(f144);
      for (int i = 0; i < 3; ++i) {
        looks[i](); px[i] = read_px(out);
        if (!ppm.empty()) {
          char n[80];
          std::snprintf(n, sizeof n, "%s/look_%c_view%d.ppm", ppm.c_str(), 'A' + i, v);
          if (FILE* f = std::fopen(n, "wb")) { std::fprintf(f, "P6\n%d %d\n255\n", win_w, win_h); for (int y = win_h - 1; y >= 0; --y) for (int x = 0; x < win_w; ++x) std::fwrite(&px[i][((size_t)y * win_w + x) * 4], 1, 3, f); std::fclose(f); }
        }
        if (i == 0) continue;
        double sum = 0; int mx = 0; int64_t over = 0;
        for (size_t k = 0; k < px[0].size(); ++k) { if ((k & 3) == 3) continue; const int d = std::abs(px[0][k] - px[i][k]); sum += d; mx = std::max(mx, d); if (d > 2) ++over; }
        std::printf("LOOK view=%d %s against today: mean difference %.3f of 255, largest %d, channels off by more than 2: %.3f%%\n", v, ln[i], sum / (win_w * win_h * 3.0), mx, over * 100.0 / (win_w * win_h * 3.0));
      }
    }
    for (int i = 0; i < 3; ++i) {
      steady(std::string("look ") + ln[i], out, [&](int k) { upload(k); do_merge(f144); looks[i](); });
      steady(std::string("voxel 144 d24 + ") + ln[i], out, [&](int k) { draw_voxel(vp[1][1], f144, path_cam(k), 24); upload(k); do_merge(f144); looks[i](); });
    }
    steady("voxel 144 d32 + C", out, [&](int k) { draw_voxel(vp[2][1], f144, path_cam(k), 32); upload(k); do_merge(f144); look_c(); });
    steady("voxel 288 d24 + C", out, [&](int k) { draw_voxel(vp[1][1], f288, path_cam(k), 24); upload(k); do_merge(f288); look_c(); });
    dg.clear_border();
  }

  dg.destroy();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  std::printf("DONE in %.1f s\n", (now_ms() - start) / 1000);
  return 0;
}
