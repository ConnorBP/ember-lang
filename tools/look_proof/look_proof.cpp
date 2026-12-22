// look_proof - today's screen look against cheaper ones: the cost of every pass and the difference of every picture.
//   look_proof --scenes FILE [--window] [--budget SECONDS] [--frames N] [--size WxH] [--ppm DIR] [--only a,b,...]
//   look_proof --scenes FILE --compare WxH[,WxH...] [--looks soft,glow,...] [--ppm DIR] [--variant full|early|...]     (a PC job)
// tools/look_proof/today is the display as it was before this work, kept so the two can always be compared.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#define private public
#include "today/today_gl.hpp"
#undef private

using namespace ember::display;
typedef gl::GLuint GLuint;
typedef gl::GLint GLint;
typedef gl::GLsizei GLsizei;
typedef gl::GLenum GLenum;
#include "variants.inc"

static gl::Gles2 g;
struct Extra {
  void(EMBER_GLAPI* Finish)(void) = nullptr;
  void(EMBER_GLAPI* Flush)(void) = nullptr;
  void(EMBER_GLAPI* BufferSubData)(GLenum, ptrdiff_t, ptrdiff_t, const void*) = nullptr;
  void(EMBER_GLAPI* GenQueries)(GLsizei, GLuint*) = nullptr;
  void(EMBER_GLAPI* BeginQuery)(GLenum, GLuint) = nullptr;
  void(EMBER_GLAPI* EndQuery)(GLenum) = nullptr;
  void(EMBER_GLAPI* GetQueryObjectuiv)(GLuint, GLenum, GLuint*) = nullptr;
} x;

static double now_ms() {
  static const double f = 1000.0 / (double)SDL_GetPerformanceFrequency();
  return (double)SDL_GetPerformanceCounter() * f;
}
static std::string read_line(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return "";
  char b[256] = {};
  const size_t n = std::fread(b, 1, sizeof b - 1, f);
  std::fclose(f);
  std::string s(b, n);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}
static std::string g_devfreq;
static std::string mhz() { return g_devfreq.empty() ? "" : " gpu_mhz=" + std::to_string(std::atoll(read_line(g_devfreq + "/cur_freq").c_str()) / 1000000); }
static void gl_check(const std::string& where) {
  for (int i = 0; i < 8; ++i) {
    const GLenum e = g.GetError();
    if (!e) return;
    std::printf("GLERROR %s 0x%04x\n", where.c_str(), e);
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
static double g_deadline = 1e18;
static int g_frames = 60;
static bool late(const std::string& name) {
  if (now_ms() < g_deadline) return false;
  std::printf("SKIPPED %s (out of time)\n", name.c_str());
  return true;
}

// ------------------------------------------------------------------ scenes
struct Scene { std::string name; int level = 100; bool plane = false; uint8_t pal[64]; std::vector<uint8_t> fb, lp; };
static std::vector<Scene> load_scenes(const std::string& path) {
  std::vector<Scene> out;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return out;
  char magic[8]; uint32_t n = 0;
  if (std::fread(magic, 1, 8, f) == 8 && !std::memcmp(magic, "LOOKSCN1", 8) && std::fread(&n, 4, 1, f) == 1)
    for (uint32_t i = 0; i < n; ++i) {
      Scene s; char nm[48]; uint8_t lv[2];
      s.fb.resize(23040); s.lp.resize(23040);
      if (std::fread(nm, 1, 48, f) != 48 || std::fread(lv, 1, 2, f) != 2 || std::fread(s.pal, 1, 64, f) != 64 || std::fread(s.fb.data(), 1, 23040, f) != 23040 ||
          std::fread(s.lp.data(), 1, 23040, f) != 23040) break;
      nm[47] = 0; s.name = nm; s.level = lv[0]; s.plane = lv[1] != 0;
      out.push_back(s);
    }
  std::fclose(f);
  return out;
}

// ------------------------------------------------------------------ the trial look
struct Rect { int x, y, w, h; };
struct Fbo { GLuint fbo = 0, tex = 0; int w = 0, h = 0; };
static Fbo make_fbo(int w, int h, GLenum filter) {
  Fbo f;
  f.w = w; f.h = h;
  g.ActiveTexture(gl::TEXTURE0);
  g.GenTextures(1, &f.tex); g.BindTexture(gl::TEXTURE_2D, f.tex);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, (GLint)filter); g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, (GLint)filter);
  g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, (GLint)gl::CLAMP_TO_EDGE); g.TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, (GLint)gl::CLAMP_TO_EDGE);
  g.TexImage2D(gl::TEXTURE_2D, 0, (GLint)gl::RGBA, w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
  g.GenFramebuffers(1, &f.fbo); g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo);
  g.FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, f.tex, 0);
  if (g.CheckFramebufferStatus(gl::FRAMEBUFFER) != gl::FRAMEBUFFER_COMPLETE) std::printf("FAIL framebuffer %dx%d\n", w, h);
  return f;
}
static void into(const Fbo& f) { g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo); g.Viewport(0, 0, f.w, f.h); g.ClearColor(0, 0, 0, 1); g.Clear(gl::COLOR_BUFFER_BIT); }

struct Trial {
  today::DisplayGl* d = nullptr;   // its uploads, bloom passes and border texture are used as they are
  GLuint cells_p = 0, halo_p = 0, full = 0, early = 0, plain = 0, full_hp = 0, plain_hp = 0, copy = 0, lit = 0, blur_mp = 0;
  Fbo cells, halo, lit_t;
  GLuint mesh = 0, strips = 0;
  int n_mesh = 0;
  static GLuint prog(const std::string& vs, const std::string& fs) {
    const double t0 = now_ms();
    GLuint s[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
      s[i] = g.CreateShader(i ? gl::FRAGMENT_SHADER : gl::VERTEX_SHADER);
      const char* p = i ? fs.c_str() : vs.c_str();
      g.ShaderSource(s[i], 1, &p, nullptr); g.CompileShader(s[i]);
      GLint ok = 0; g.GetShaderiv(s[i], gl::COMPILE_STATUS, &ok);
      if (!ok) { char log[4096] = {}; g.GetShaderInfoLog(s[i], sizeof log - 1, nullptr, log); std::printf("FAIL compile\n%s\n%s\n", p, log); std::exit(3); }
    }
    const GLuint id = g.CreateProgram();
    g.AttachShader(id, s[0]); g.AttachShader(id, s[1]); g.BindAttribLocation(id, 0, "a_pos"); g.BindAttribLocation(id, 1, "a_loc"); g.LinkProgram(id);
    GLint ok = 0; g.GetProgramiv(id, gl::LINK_STATUS, &ok);
    if (!ok) { char log[4096] = {}; g.GetProgramInfoLog(id, sizeof log - 1, nullptr, log); std::printf("FAIL link %s\n", log); std::exit(3); }
    std::printf("COMPILE %.1f ms\n", now_ms() - t0);
    return id;
  }
  void init(today::DisplayGl& dg) {
    d = &dg;
    const std::string cell_head = std::string(today::glsl::kFS_EMIT).substr(0, std::string(today::glsl::kFS_EMIT).find("vec3 em("));   // HEAD + CELL
    cells_p = prog(today::glsl::kVS, cell_head + kFSCells);
    halo_p = prog(today::glsl::kVS, std::string(today::glsl::kHEAD) + kFSHalo);
    full = prog(kVSMesh, kFSFull); early = prog(kVSMesh, kFSEarly); plain = prog(kVSMesh, kFSPlain); copy = prog(kVSMesh, kFSCopy); lit = prog(today::glsl::kVS, std::string(today::glsl::kHEAD) + kFSLit);
    blur_mp = prog(today::glsl::kVS, kFSBlurMp);
    full_hp = prog(kVSMeshHp, std::string(today::glsl::kHEAD) + kFSFullHp); plain_hp = prog(kVSMeshHp, std::string(today::glsl::kHEAD) + kFSPlainHp);
    cells = make_fbo(160, 144, gl::NEAREST); halo = make_fbo(80, 72, gl::LINEAR); lit_t = make_fbo(160, 144, gl::NEAREST);
    std::vector<float> v;
    const int T = 8;
    for (int y = 0; y < 144; y += T) for (int xx = 0; xx < 160; xx += T) {
      const float q[6][2] = {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}};
      for (auto& c : q) { v.push_back(xx + c[0] * T); v.push_back(y + c[1] * T); v.push_back(c[0] * T); v.push_back(c[1] * T); }
    }
    n_mesh = (int)v.size() / 4;
    g.GenBuffers(1, &mesh); g.BindBuffer(gl::ARRAY_BUFFER, mesh); g.BufferData(gl::ARRAY_BUFFER, (gl::GLsizeiptr)(v.size() * 4), v.data(), gl::STATIC_DRAW);
    gl_check("trial init");
  }
  GLint U(GLuint p, const char* n) { return g.GetUniformLocation(p, n); }
  void quad() { d->bind_quad(); g.DrawArrays(gl::TRIANGLE_STRIP, 0, 4); }
  void cells_pass(const PassPlan& pl, const Fbo& to) {
    into(to); g.UseProgram(cells_p);
    d->bind(0, d->t_idx_); d->bind(1, d->t_lut_); d->bind(2, d->t_lvl_);
    g.Uniform1i(U(cells_p, "u_idx"), 0); g.Uniform1i(U(cells_p, "u_lut"), 1); g.Uniform1i(U(cells_p, "u_lvl"), 2);
    g.Uniform1f(U(cells_p, "u_level"), (float)pl.u_level); g.Uniform1f(U(cells_p, "u_plane"), (float)pl.u_plane);
    g.Uniform1f(U(cells_p, "u_vig"), pl.u_fx > 0 ? (float)pl.u_vig : 0.f); g.Uniform1f(U(cells_p, "u_gain"), (float)pl.u_gain);
    quad();
  }
  void bloom(const PassPlan& pl) {
    d->bind_quad();
    d->bind(0, d->t_idx_); d->bind(1, d->t_lut_); d->bind(2, d->t_lvl_);
    d->into(d->A_.fbo, 80, 72); g.UseProgram(d->emit_.id); d->cell_uniforms(d->emit_, pl.u_level, pl.u_plane); g.DrawArrays(gl::TRIANGLE_STRIP, 0, 4);
    d->blur(d->A_, d->B_, pl.blur[0]); d->blur(d->B_, d->A_, pl.blur[1]);
    if (pl.wide) { d->blur(d->A_, d->C_, pl.blur[2]); d->blur(d->C_, d->D_, pl.blur[3]); }
  }
  double halo_scale = 1;           // the halo texture holds light / halo_scale
  void halo_pass(const PassPlan& pl, const Fbo& to) {
    into(to); g.UseProgram(halo_p);
    d->bind(3, d->A_.tex); d->bind(4, pl.wide ? d->D_.tex : d->t_black_);
    g.Uniform1i(U(halo_p, "u_b1"), 3); g.Uniform1i(U(halo_p, "u_b2"), 4);
    g.Uniform1f(U(halo_p, "u_k1"), (float)(pl.u_k1 / halo_scale)); g.Uniform1f(U(halo_p, "u_k2"), (float)(pl.u_k2 / halo_scale));
    quad();
  }
  // the picture into the framebuffer and viewport in force
  void window(GLuint p, const PassPlan& pl, GLuint cells_tex, bool as_quad = false) {
    g.UseProgram(p);
    d->bind(0, cells_tex); d->bind(3, halo.tex);
    g.Uniform1i(U(p, "u_cells"), 0); g.Uniform1i(U(p, "u_halo"), 3);
    const double gap = pl.u_fx > 0 ? pl.u_gap : 0;
    g.Uniform4f(U(p, "u_gap"), (float)(1.0 / pl.u_s), (float)(1 - gap), (float)std::sqrt(1 - gap), (float)halo_scale);
    g.Uniform4f(U(p, "u_look"), pl.u_fx > 0 ? (float)pl.u_vig : 0.f, (float)pl.u_gain, 0, 0);
    if (as_quad) { quad(); return; }
    g.BindBuffer(gl::ARRAY_BUFFER, mesh);
    g.EnableVertexAttribArray(0); g.EnableVertexAttribArray(1);
    g.VertexAttribPointer(0, 2, gl::FLOAT, 0, 16, nullptr); g.VertexAttribPointer(1, 2, gl::FLOAT, 0, 16, (const void*)8);
    g.DrawArrays(4 /* TRIANGLES */, 0, n_mesh);
    d->bind_quad();
  }
  void border(int W, int H, const Rect& r) {   // the frame, only where the picture is not
    if (!d->has_border_) return;
    g.UseProgram(d->blit_.id);
    d->bind_quad();
    const Rect s[4] = {{0, 0, W, r.y}, {0, r.y + r.h, W, H - r.y - r.h}, {0, r.y, r.x, r.h}, {r.x + r.w, r.y, W - r.x - r.w, r.h}};
    for (const Rect& q : s) {
      if (q.w <= 0 || q.h <= 0) continue;
      g.Viewport(q.x, H - q.y - q.h, q.w, q.h);
      const float xf[4] = {(float)q.w / W, -(float)q.h / H, (float)q.x / W, (float)(q.y + q.h) / H};
      d->blit(d->border_tex_, xf);
    }
  }
  static void bare(const Fbo& to) {
    g.BindFramebuffer(gl::FRAMEBUFFER, to.fbo); g.Viewport(0, 0, to.w, to.h);
    g.ClearColor(11.0f / 255.0f, 14.0f / 255.0f, 20.0f / 255.0f, 1.0f); g.Clear(gl::COLOR_BUFFER_BIT);
  }
  void present(GLuint p, const PassPlan& pl, const Fbo& to, const Rect& r, GLuint cells_tex) {
    bare(to);
    border(to.w, to.h, r);
    g.Viewport(r.x, to.h - r.y - r.h, r.w, r.h);
    window(p, pl, cells_tex);
  }
};
static void upload(today::DisplayGl& d, const Scene& s) {
  d.bind(0, d.t_idx_); g.TexSubImage2D(gl::TEXTURE_2D, 0, 0, 0, 160, 144, gl::LUMINANCE, gl::UNSIGNED_BYTE, s.fb.data());
  if (s.plane) { d.bind(2, d.t_lvl_); g.TexSubImage2D(gl::TEXTURE_2D, 0, 0, 0, 160, 144, gl::LUMINANCE, gl::UNSIGNED_BYTE, s.lp.data()); }
}
static bool glows(const today::DisplayGl& d, const Scene& s) {
  for (int i = 0; i < 23040; ++i) {
    const int l = s.plane && s.lp[i] <= 100 ? s.lp[i] : s.level;
    const uint8_t* e = &d.lut_[((128 + (size_t)l) * 16 + (s.fb[i] & 15)) * 4];
    if (e[0] | e[1] | e[2]) return true;
  }
  return false;
}
// the frame a shell of this window size draws round the picture: here only its place matters
static Rect screen_rect(int W, int H) {
  const int s = std::max(1, std::min(W / 160, H / 144));
  return {(W - 160 * s) / 2, (H - 144 * s) / 2, 160 * s, 144 * s};
}
static std::vector<uint8_t> read_px(const Fbo& f) {
  std::vector<uint8_t> v((size_t)f.w * f.h * 4);
  g.BindFramebuffer(gl::FRAMEBUFFER, f.fbo);
  g.PixelStorei(gl::PACK_ALIGNMENT, 1);
  g.ReadPixels(0, 0, f.w, f.h, gl::RGBA, gl::UNSIGNED_BYTE, v.data());
  return v;
}
static void write_ppm(const std::string& path, const std::vector<uint8_t>& px, int w, int h) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "P6\n%d %d\n255\n", w, h);
  std::vector<uint8_t> row((size_t)w * 3);
  for (int y = h - 1; y >= 0; --y) { for (int i = 0; i < w; ++i) for (int c = 0; c < 3; ++c) row[(size_t)i * 3 + c] = px[((size_t)y * w + i) * 4 + c]; std::fwrite(row.data(), 1, row.size(), f); }
  std::fclose(f);
}

struct Diff { double sum[3] = {0, 0, 0}; int mx[3] = {0, 0, 0}; int64_t over1 = 0, over2 = 0, over4 = 0, n = 0; int at_x = 0, at_y = 0, worst = 0; };
static void add_diff(Diff& D, const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int W, int H, const Rect& r) {
  for (int y = 0; y < H; ++y) for (int i = 0; i < W; ++i) {
    const int ty = H - 1 - y;                          // from the top
    if (i < r.x || i >= r.x + r.w || ty < r.y || ty >= r.y + r.h) continue;
    const size_t o = ((size_t)y * W + i) * 4;
    int big = 0;
    for (int c = 0; c < 3; ++c) { const int d = std::abs((int)a[o + c] - (int)b[o + c]); D.sum[c] += d; D.mx[c] = std::max(D.mx[c], d); big = std::max(big, d); }
    ++D.n;
    if (big > 1) ++D.over1;
    if (big > 2) ++D.over2;
    if (big > 4) ++D.over4;
    if (big > D.worst) { D.worst = big; D.at_x = i; D.at_y = ty; }
  }
}
static bool in_list(const std::string& l, const std::string& s) { return l.empty() || ("," + l + ",").find("," + s + ",") != std::string::npos; }

int main(int argc, char** argv) {
  bool window = false;
  double budget = 0;
  std::string scenes_f, ppm, only, compare, looks = "off,crisp,soft,glow", variant = "early";
  int win_w = 720, win_h = 720;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--window") window = true;
    else if (a == "--scenes") scenes_f = next();
    else if (a == "--ppm") ppm = next();
    else if (a == "--only") only = next();
    else if (a == "--compare") compare = next();
    else if (a == "--looks") looks = next();
    else if (a == "--variant") variant = next();
    else if (a == "--frames") g_frames = std::max(6, std::atoi(next().c_str()));
    else if (a == "--budget") budget = std::atof(next().c_str());
    else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &win_w, &win_h);
    else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
  }
  const double start = now_ms();
  if (budget > 0) g_deadline = start + budget * 1000;
  const std::vector<Scene> scenes = load_scenes(scenes_f);
  if (scenes.empty()) { std::printf("FAIL no scenes in '%s'\n", scenes_f.c_str()); return 1; }
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
  if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("FAIL SDL_Init: %s\n", SDL_GetError()); return 1; }
  SDL_version sv;
  SDL_GetVersion(&sv);
  std::printf("INFO sdl=%d.%d.%d video=%s\n", sv.major, sv.minor, sv.patch, SDL_GetCurrentVideoDriver());
  // the same context request as console/native/pocket_sdl_gl.cpp
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8); SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8); SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0); SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_Window* win = SDL_CreateWindow("look_proof", 0, 0, win_w, win_h, SDL_WINDOW_OPENGL | (window ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
  if (!win) { std::printf("FAIL window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(win);
  if (!ctx) { std::printf("FAIL context: %s\n", SDL_GetError()); return 1; }
  SDL_GL_MakeCurrent(win, ctx);
  if (window) SDL_GL_GetDrawableSize(win, &win_w, &win_h);
  auto get = [](const char* n, void*) -> void* { return SDL_GL_GetProcAddress(n); };
  std::string missing;
  if (!g.load(get, nullptr, missing)) { std::printf("FAIL missing GLES2: %s\n", missing.c_str()); return 1; }
#define LX(name, sym) x.name = reinterpret_cast<decltype(x.name)>(SDL_GL_GetProcAddress(sym))
  LX(Finish, "glFinish"); LX(Flush, "glFlush"); LX(BufferSubData, "glBufferSubData");
  auto S = [](GLenum e) { const uint8_t* p = g.GetString(e); return std::string(p ? (const char*)p : "?"); };
  const bool has_tq = S(0x1F03).find("GL_EXT_disjoint_timer_query") != std::string::npos;
  if (has_tq) { LX(GenQueries, "glGenQueriesEXT"); LX(BeginQuery, "glBeginQueryEXT"); LX(EndQuery, "glEndQueryEXT"); LX(GetQueryObjectuiv, "glGetQueryObjectuivEXT"); }
  for (const char* p : {"/sys/class/devfreq/ff400000.gpu", "/sys/class/devfreq/gpu"})
    if (g_devfreq.empty() && !read_line(std::string(p) + "/cur_freq").empty()) g_devfreq = p;
  GLint db[3] = {0, 0, 0};
  g.BindFramebuffer(gl::FRAMEBUFFER, 0);
  g.GetIntegerv(0x0D56, &db[0]); g.GetIntegerv(0x0D57, &db[1]); g.GetIntegerv(0x80A9, &db[2]);   // depth bits, stencil bits, samples
  std::printf("INFO renderer=%s\nINFO version=%s\nINFO drawable=%dx%d window_depth=%d stencil=%d samples=%d timer_query=%d%s\n", S(gl::RENDERER).c_str(), S(gl::VERSION).c_str(), win_w, win_h, db[0], db[1], db[2], has_tq ? 1 : 0, mhz().c_str());

  today::DisplayGl dg;
  std::string err;
  if (!dg.init(g, err)) { std::printf("FAIL DisplayGl: %s\n", err.c_str()); return 1; }
  dg.set_palette(scenes[0].pal);
  dg.set_look(kPresets[kDefaultPreset], 0);
  Trial tr;
  tr.init(dg);
  auto vprog = [&](const std::string& v) { return v == "full" ? tr.full : v == "early" ? tr.early : v == "fullhp" ? tr.full_hp : v == "plain" ? tr.plain : tr.early; };

  // ================================================================ pictures
  auto draw_new = [&](const Scene& s, const DrawState& st, const PresetDef& P, const Fbo& to, const Rect& r, const std::string& v) {
    const PassPlan pl = plan_passes(st, P, 0, true);
    upload(dg, s);
    tr.cells_pass(pl, tr.cells);
    const bool halo = pl.bloom && glows(dg, s);
    tr.halo_scale = pl.u_k1 + pl.u_k2;
    if (halo) { tr.bloom(pl); tr.halo_pass(pl, tr.halo); }
    if (v == "lit") {
      if (halo) { into(tr.lit_t); tr.window(tr.lit, pl, tr.cells.tex, true); }
      tr.present(tr.plain, pl, to, r, halo ? tr.lit_t.tex : tr.cells.tex);
    } else tr.present(halo ? vprog(v) : tr.plain, pl, to, r, tr.cells.tex);
  };
  if (!compare.empty()) {
    size_t i = 0;
    while (i < compare.size()) {
      int W = 0, H = 0, used = 0;
      if (std::sscanf(compare.c_str() + i, "%dx%d%n", &W, &H, &used) < 2) break;
      i += (size_t)used + 1;
      const Fbo a = make_fbo(W, H, gl::NEAREST), b = make_fbo(W, H, gl::NEAREST);
      const Rect r = screen_rect(W, H);
      std::vector<uint32_t> frame((size_t)W * H, 0xff302820u);
      dg.set_border(frame.data(), W, H);
      for (const char* ln : {"off", "crisp", "soft", "glow"}) {
        if (!in_list(looks, ln)) continue;
        int look = 0;
        parse_look(ln, look);
        for (int mode = 0; mode < 3; ++mode) {         // as it is; Calm (half the glow, a flash gain); a dim backlight
          Diff all;
          std::string worst;
          for (const Scene& s : scenes) {
            dg.set_palette(s.pal);
            dg.set_look(preset_for_look(look), 0);
            DrawState st;
            st.level = mode == 2 ? s.level * 35 / 100 : s.level; st.plane = s.plane; st.s = r.w / 160; st.fx = look != kLookOff;
            st.glow = mode == 1 ? 0.5 : 1; st.gain = mode == 1 ? 0.62 : 1;
            Scene t = s;
            t.level = st.level;
            dg.draw(st, s.fb.data(), s.plane ? s.lp.data() : nullptr);
            dg.present(a.fbo, W, H, r.x, r.y, r.w, r.h, true);
            const std::vector<uint8_t> pa = read_px(a);
            draw_new(t, st, preset_for_look(look), b, r, variant);
            const std::vector<uint8_t> pb = read_px(b);
            Diff one;
            add_diff(one, pa, pb, W, H, r);
            if (one.worst > all.worst) { all.worst = one.worst; all.at_x = one.at_x; all.at_y = one.at_y; worst = s.name; }
            for (int c = 0; c < 3; ++c) { all.sum[c] += one.sum[c]; all.mx[c] = std::max(all.mx[c], one.mx[c]); }
            all.over1 += one.over1; all.over2 += one.over2; all.over4 += one.over4; all.n += one.n;
            if (in_list(only, "scenes") && !only.empty())
              std::printf("  %-24s %-5s max %d mean %.3f over1 %.3f%% over2 %.3f%% at %d,%d\n", s.name.c_str(), ln, one.worst, (one.sum[0] + one.sum[1] + one.sum[2]) / (3.0 * one.n), one.over1 * 100.0 / one.n, one.over2 * 100.0 / one.n, one.at_x, one.at_y);
            if (!ppm.empty() && mode == 0) {
              const std::string base = ppm + "/" + s.name + "_" + ln + "_" + std::to_string(W) + "x" + std::to_string(H);
              write_ppm(base + "_today.ppm", pa, W, H); write_ppm(base + "_new.ppm", pb, W, H);
            }
          }
          std::printf("DIFF %4dx%-4d s=%d %-5s %-5s largest R %d G %d B %d  mean R %.3f G %.3f B %.3f  pixels off by >1 %.3f%% >2 %.4f%% >4 %.4f%%  worst %s at %d,%d\n", W, H, r.w / 160, ln,
                      mode == 0 ? "plain" : mode == 1 ? "calm" : "dim", all.mx[0], all.mx[1], all.mx[2], all.sum[0] / all.n, all.sum[1] / all.n, all.sum[2] / all.n, all.over1 * 100.0 / all.n,
                      all.over2 * 100.0 / all.n, all.over4 * 100.0 / all.n, worst.c_str(), all.at_x, all.at_y);
          std::fflush(stdout);
        }
      }
      gl_check("compare");
    }
  }

  // ================================================================ times
  if (compare.empty()) {
    const Fbo out[2] = {make_fbo(win_w, win_h, gl::NEAREST), make_fbo(win_w, win_h, gl::NEAREST)};   // RGBA8 stand-ins for the window's two buffers
    const Rect r = screen_rect(win_w, win_h);
    std::vector<uint32_t> frame((size_t)win_w * win_h, 0xff302820u);
    dg.set_border(frame.data(), win_w, win_h);
    dg.ensure_composite(r.w / 160);
    DrawState st;
    st.s = r.w / 160;
    std::printf("INFO picture=%dx%d scale=%d\n", r.w, r.h, st.s);
    auto find = [&](const char* n) -> const Scene& { for (const Scene& s : scenes) if (s.name == n) return s; return scenes[0]; };
    auto plan = [&](const Scene& s) { st.level = s.level; st.plane = s.plane; return plan_passes(st, kPresets[kDefaultPreset], 0, true); };
    // One pass alone: K of them in turn into two targets, then one wait. `each` leaves out what a frame waits for once.
    auto pass = [&](const std::string& name, int K, const std::function<void(int)>& f) {
      if (!in_list(only, "passes") || late(name)) return;
      auto run = [&](int k) { const double a = now_ms(); for (int i = 0; i < k; ++i) f(i); const double c = now_ms(); x.Finish(); return std::make_pair(now_ms() - a, c - a); };
      run(3);
      std::vector<double> one, many, cpu;
      for (int i = 0; i < 9; ++i) { one.push_back(run(1).first); const auto t = run(K); many.push_back(t.first); cpu.push_back(t.second / K); }
      const double a = stat_of(one).p50, b = stat_of(many).p50;
      std::printf("PASS %-44s each=%6.3f ms  alone+wait=%6.3f ms  cpu calls=%.3f ms%s\n", name.c_str(), (b - a) / (K - 1), a, stat_of(cpu).p50, mhz().c_str());
      std::fflush(stdout);
      gl_check(name);
    };
    const Scene& busy = find("blaze_maze_t1500");       // halo nearly everywhere
    const Scene& lights = find("mosskeep_t1500");       // the light plane is on
    dg.set_palette(busy.pal);
    dg.set_look(kPresets[kDefaultPreset], 0);
    PassPlan pl = plan(busy);
    const int L = 5;                                     // GL_TRIANGLE_STRIP
    dg.draw(st, busy.fb.data(), nullptr);
    tr.halo_scale = pl.u_k1 + pl.u_k2;
    tr.cells_pass(pl, tr.cells); tr.bloom(pl); tr.halo_pass(pl, tr.halo);
    const Fbo small[2] = {make_fbo(160, 144, gl::NEAREST), make_fbo(160, 144, gl::NEAREST)}, half[2] = {make_fbo(80, 72, gl::LINEAR), make_fbo(80, 72, gl::LINEAR)},
              quarter[2] = {make_fbo(40, 36, gl::LINEAR), make_fbo(40, 36, gl::LINEAR)}, comp[2] = {make_fbo(r.w, r.h, gl::NEAREST), make_fbo(r.w, r.h, gl::NEAREST)};
    auto t_of = [](const Fbo& f) { today::DisplayGl::Target t; t.fbo = f.fbo; t.tex = f.tex; t.w = f.w; t.h = f.h; t.ok = true; return t; };
    pass("wait only", 8, [&](int) {});
    pass("empty 80x72", 16, [&](int i) { into(half[i & 1]); });
    pass("empty 160x144", 16, [&](int i) { into(small[i & 1]); });
    pass("empty 720x720 (the clear)", 12, [&](int i) { Trial::bare(out[i & 1]); });
    pass("today: upload picture", 8, [&](int i) { upload(dg, i & 1 ? busy : find("last_ember_t700")); into(small[i & 1]); });
    pass("today: P1 emit 80x72", 16, [&](int i) {
      dg.bind_quad(); dg.bind(0, dg.t_idx_); dg.bind(1, dg.t_lut_); dg.bind(2, dg.t_lvl_);
      into(half[i & 1]); g.UseProgram(dg.emit_.id); dg.cell_uniforms(dg.emit_, 100, 0); g.DrawArrays(L, 0, 4);
    });
    pass("today: P2 blur 80x72", 16, [&](int i) { dg.bind_quad(); dg.blur(dg.A_, t_of(half[i & 1]), pl.blur[0]); });
    pass("today: P4 blur 40x36", 16, [&](int i) { dg.bind_quad(); dg.blur(dg.A_, t_of(quarter[i & 1]), pl.blur[2]); });
    auto comp_today = [&](bool plane) {
      g.UseProgram(dg.comp_.id); dg.bind_quad();
      dg.bind(0, dg.t_idx_); dg.bind(1, dg.t_lut_); dg.bind(2, dg.t_lvl_); dg.bind(3, dg.A_.tex); dg.bind(4, dg.D_.tex);
      dg.cell_uniforms(dg.comp_, pl.u_level, plane ? 1 : 0); g.Uniform1i(dg.comp_.u_b1, 3); g.Uniform1i(dg.comp_.u_b2, 4);
      g.DrawArrays(L, 0, 4);
    };
    pass("today: P6 composite 640x576", 5, [&](int i) { into(comp[i & 1]); comp_today(false); });
    pass("today: P6 composite, light plane", 5, [&](int i) { into(comp[i & 1]); comp_today(true); });
    pass("today: present (frame, then picture)", 6, [&](int i) { dg.present(out[i & 1].fbo, win_w, win_h, r.x, r.y, r.w, r.h, true); });
    pass("today: present, frame only", 6, [&](int i) { dg.present(out[i & 1].fbo, win_w, win_h, 0, 0, 0, 0, true); });
    pass("new: cells 160x144", 16, [&](int i) { tr.cells_pass(pl, small[i & 1]); });
    pass("new: halo 80x72", 16, [&](int i) { tr.halo_pass(pl, half[i & 1]); });
    pass("new: P2 blur, 16-bit", 16, [&](int i) {
      const Fbo& t = half[i & 1];
      into(t); g.UseProgram(tr.blur_mp); dg.bind_quad(); dg.bind(0, dg.A_.tex);
      g.Uniform1i(tr.U(tr.blur_mp, "u_tex"), 0); g.Uniform2f(tr.U(tr.blur_mp, "u_dst"), 80, 72); g.Uniform2f(tr.U(tr.blur_mp, "u_off"), 1.f / 80, 0);
      g.Uniform1f(tr.U(tr.blur_mp, "u_w0"), (float)pl.blur[0].w0); g.Uniform4f(tr.U(tr.blur_mp, "u_w"), (float)pl.blur[0].w[0], (float)pl.blur[0].w[1], (float)pl.blur[0].w[2], (float)pl.blur[0].w[3]);
      g.DrawArrays(L, 0, 4);
    });
    pass("new: frame only, 4 strips", 8, [&](int i) { Trial::bare(out[i & 1]); tr.border(win_w, win_h, r); });
    auto only_pic = [&](GLuint p, int i, bool quad = false) { const Fbo& o = out[i & 1]; Trial::bare(o); g.Viewport(r.x, o.h - r.y - r.h, r.w, r.h); tr.window(p, pl, tr.cells.tex, quad); };
    pass("window: one read a pixel (the floor)", 8, [&](int i) { only_pic(tr.copy, i); });
    pass("window: no halo", 8, [&](int i) { only_pic(tr.plain, i); });
    pass("window: no halo, 32-bit", 8, [&](int i) { only_pic(tr.plain_hp, i); });
    pass("window: halo", 6, [&](int i) { only_pic(tr.full, i); });
    pass("window: halo, early out", 6, [&](int i) { only_pic(tr.early, i); });
    pass("window: halo, 32-bit", 6, [&](int i) { only_pic(tr.full_hp, i); });
    { into(tr.halo); }
    pass("window: halo, early out, none there", 6, [&](int i) { only_pic(tr.early, i); });
    tr.halo_pass(pl, tr.halo);

    // Whole frames. finish = one frame alone, waited for; frame = many in a row, two in flight (what limits the frame rate); cpu = time in GL calls.
    void*(EMBER_GLAPI * Fence)(GLenum, GLuint) = nullptr; GLenum(EMBER_GLAPI * Wait)(void*, GLuint, uint64_t) = nullptr; void(EMBER_GLAPI * Del)(void*) = nullptr;
    if (S(gl::VERSION).find("ES 3") != std::string::npos) {
      Fence = reinterpret_cast<decltype(Fence)>(SDL_GL_GetProcAddress("glFenceSync")); Wait = reinterpret_cast<decltype(Wait)>(SDL_GL_GetProcAddress("glClientWaitSync")); Del = reinterpret_cast<decltype(Del)>(SDL_GL_GetProcAddress("glDeleteSync"));
    }
    const bool fences = Fence && Wait && Del;
    auto whole = [&](const std::string& name, const std::function<void(int)>& f) {
      if (!in_list(only, "frames") || late(name)) return;
      for (int i = 0; i < 4; ++i) f(i);
      x.Finish();
      std::vector<double> fin, cpu;
      for (int i = 0; i < g_frames / 2; ++i) { const double a = now_ms(); f(i); x.Finish(); fin.push_back(now_ms() - a); }
      void* fence[2] = {nullptr, nullptr};
      double t0 = 0;
      for (int i = 0; i < g_frames + 6; ++i) {
        void*& fe = fence[i & 1];
        if (fe) { Wait(fe, 1, 1000000000ull); Del(fe); fe = nullptr; }
        const double a = now_ms();
        if (i == 6) t0 = a;
        f(i);
        if (fences) fe = Fence(0x9117, 0);
        x.Flush();
        if (i >= 6) cpu.push_back(now_ms() - a);
      }
      x.Finish();
      const double all = (now_ms() - t0) / g_frames;
      for (void*& fe : fence) if (fe) { Del(fe); fe = nullptr; }
      double tq = -1;
      if (has_tq) {
        GLuint q = 0; x.GenQueries(1, &q);
        x.BeginQuery(0x88BF, q); for (int i = 0; i < 20; ++i) f(i); x.EndQuery(0x88BF); x.Finish();
        GLuint ns = 0; x.GetQueryObjectuiv(q, 0x8866, &ns); tq = ns / 20.0 / 1e6;
      }
      const Stat a = stat_of(fin), c = stat_of(cpu);
      std::printf("FRAME %-40s finish p50=%5.2f p95=%5.2f max=%5.2f  frame=%5.2f  cpu mean=%.2f p95=%.2f  timer=%.2f ms%s\n", name.c_str(), a.p50, a.p95, a.max, all, c.mean, c.p95, tq, mhz().c_str());
      std::fflush(stdout);
      gl_check(name);
    };
    auto frame_today = [&](const Scene& s, const Fbo& o) { plan(s); dg.draw(st, s.fb.data(), s.plane ? s.lp.data() : nullptr); dg.present(o.fbo, win_w, win_h, r.x, r.y, r.w, r.h, true); };
    auto frame_new = [&](const Scene& s, const Fbo& o, const std::string& v) { plan(s); draw_new(s, st, kPresets[kDefaultPreset], o, r, v); };
    const char* pick[] = {"blaze_maze_t1500", "mosskeep_t1500", "last_ember_t700", "sunward_title", "updraft_t3000", "ember_pinball_t700", "warmlings_t1500", "glacier_slide_title"};
    for (const char* n : pick) {
      const Scene& s = find(n);
      dg.set_palette(s.pal); dg.set_look(kPresets[kDefaultPreset], 0);
      int zero = 0;
      { plan(s); draw_new(s, st, kPresets[kDefaultPreset], out[0], r, "early"); const std::vector<uint8_t> h = glows(dg, s) ? read_px(tr.halo) : std::vector<uint8_t>(80 * 72 * 4, 0); for (int i = 0; i < 5760; ++i) if (!(h[i * 4] | h[i * 4 + 1] | h[i * 4 + 2])) ++zero; }
      std::printf("SCENE %s plane=%d glows=%d no halo on %.0f%% of the picture\n", n, s.plane ? 1 : 0, glows(dg, s) ? 1 : 0, zero * 100.0 / 5760);
      whole(std::string(n) + " today", [&](int i) { frame_today(s, out[i & 1]); });
      whole(std::string(n) + " new", [&](int i) { frame_new(s, out[i & 1], "early"); });
      whole(std::string(n) + " new, no early out", [&](int i) { frame_new(s, out[i & 1], "full"); });
    }
    whole("small changes: halo once a cell", [&](int i) { frame_new(lights, out[i & 1], "lit"); });

    // the pictures of both, and how far apart they are on this GPU
    if (in_list(only, "pictures"))
      for (const char* n : pick) {
        const Scene& s = find(n);
        dg.set_palette(s.pal); dg.set_look(kPresets[kDefaultPreset], 0);
        frame_today(s, out[0]); const std::vector<uint8_t> a = read_px(out[0]);
        frame_new(s, out[1], "early"); const std::vector<uint8_t> b = read_px(out[1]);
        Diff D;
        add_diff(D, a, b, win_w, win_h, r);
        std::printf("PICTURE %-22s new against today: largest %d, mean %.3f, pixels off by >1 %.3f%% >2 %.4f%% >4 %.4f%%\n", n, D.worst, (D.sum[0] + D.sum[1] + D.sum[2]) / (3.0 * D.n), D.over1 * 100.0 / D.n, D.over2 * 100.0 / D.n, D.over4 * 100.0 / D.n);
        if (!ppm.empty()) { write_ppm(ppm + "/" + n + "_today.ppm", a, win_w, win_h); write_ppm(ppm + "/" + n + "_new.ppm", b, win_w, win_h); }
      }

    // on the screen itself, with its vsync
    if (window && in_list(only, "screen"))
      for (int k = 0; k < 2; ++k) {
        const char* nm = k ? "new" : "today";
        if (late(std::string("screen ") + nm)) continue;
        SDL_GL_SetSwapInterval(1);
        const Fbo screen = {0, 0, win_w, win_h};
        std::vector<double> iv, cpu, sw;
        double prev = 0;
        for (int i = 0; i < 200; ++i) {
          const Scene& s = find(pick[(i / 25) % 8]);
          if (i % 25 == 0) { dg.set_palette(s.pal); dg.set_look(kPresets[kDefaultPreset], 0); }
          const double a = now_ms();
          if (k) frame_new(s, screen, "early"); else frame_today(s, screen);
          const double c = now_ms();
          SDL_GL_SwapWindow(win);
          const double e = now_ms();
          if (i > 20) { iv.push_back(e - prev); cpu.push_back(c - a); sw.push_back(e - c); }
          prev = e;
        }
        const Stat a = stat_of(iv), c = stat_of(cpu), w = stat_of(sw);
        std::printf("SCREEN %-6s fps=%.1f interval p50=%.2f p95=%.2f max=%.2f  cpu calls mean=%.2f p95=%.2f  swap mean=%.2f ms%s\n", nm, 1000 / a.mean, a.p50, a.p95, a.max, c.mean, c.p95, w.mean, mhz().c_str());
        std::fflush(stdout);
      }
  }
  dg.destroy();
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  std::printf("DONE in %.1f s\n", (now_ms() - start) / 1000);
  return 0;
}
